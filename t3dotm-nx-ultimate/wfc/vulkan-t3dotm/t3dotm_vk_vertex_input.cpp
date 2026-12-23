#include "t3dotm_vk_vertex_input.h"

#include <algorithm>
#include <cstddef>

#include <rex/ui/vulkan/api.h>
#include <rex/x360/shader_entry.h>
#include <rex/x360/xenos.h>

namespace t3dotm::vk {
namespace {

VkFormat NormalFormat(bool entrada_entera, bool con_signo, bool entero, VkFormat snorm,
                      VkFormat unorm, VkFormat sscaled, VkFormat uscaled, VkFormat sint,
                      VkFormat uint) {
  if (entrada_entera) return con_signo ? sint : uint;
  // v156: the Xenos vertex format has a separate 'integer/scaled' bit (d1 bit 13). Deko's
  // AtributoDe uses Sscaled/Uscaled for it; the earlier T3DOTM port ignored the flag and always
  // used Snorm/Unorm, changing the vertex values seen by the VS (e.g. an integer range became
  // 0..1). Scene VS attribute formats hit this; UI rectangle paths do not.
  if (entero) return con_signo ? sscaled : uscaled;
  return con_signo ? snorm : unorm;
}

// Port of the guest vertex format switch in deko's AtributoDe. Returns VK_FORMAT_UNDEFINED for an
// unsupported guest format (the caller rejects that draw; no substitute format is used).
VkFormat AttributeFormat(uint32_t formato, bool entrada_entera, bool con_signo, bool entero,
                         bool& r11g11b10) {
  r11g11b10 = false;
  switch (formato) {
    case 6:  // k_8_8_8_8
      return NormalFormat(entrada_entera, con_signo, entero, VK_FORMAT_R8G8B8A8_SNORM,
                          VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SSCALED,
                          VK_FORMAT_R8G8B8A8_USCALED, VK_FORMAT_R8G8B8A8_SINT,
                          VK_FORMAT_R8G8B8A8_UINT);
    case 7:  // k_2_10_10_10
      return NormalFormat(entrada_entera, con_signo, entero, VK_FORMAT_A2B10G10R10_SNORM_PACK32,
                          VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                          VK_FORMAT_A2B10G10R10_SSCALED_PACK32,
                          VK_FORMAT_A2B10G10R10_USCALED_PACK32,
                          VK_FORMAT_A2B10G10R10_SINT_PACK32,
                          VK_FORMAT_A2B10G10R10_UINT_PACK32);
    case 16:  // k_10_11_11: packed normal decoded by the VS with specialization bit 0
      if (!entrada_entera) return VK_FORMAT_UNDEFINED;
      r11g11b10 = true;
      return VK_FORMAT_R32_UINT;
    case 25:  // k_16_16
      return NormalFormat(entrada_entera, con_signo, entero, VK_FORMAT_R16G16_SNORM,
                          VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16_SSCALED,
                          VK_FORMAT_R16G16_USCALED, VK_FORMAT_R16G16_SINT,
                          VK_FORMAT_R16G16_UINT);
    case 26:  // k_16_16_16_16
      return NormalFormat(entrada_entera, con_signo, entero, VK_FORMAT_R16G16B16A16_SNORM,
                          VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R16G16B16A16_SSCALED,
                          VK_FORMAT_R16G16B16A16_USCALED, VK_FORMAT_R16G16B16A16_SINT,
                          VK_FORMAT_R16G16B16A16_UINT);
    case 31:  // k_16_16_FLOAT
      return entrada_entera ? VK_FORMAT_R16G16_UINT : VK_FORMAT_R16G16_SFLOAT;
    case 32:  // k_16_16_16_16_FLOAT
      return entrada_entera ? VK_FORMAT_R16G16B16A16_UINT : VK_FORMAT_R16G16B16A16_SFLOAT;
    case 33:  // k_32
      if (!entrada_entera) return VK_FORMAT_UNDEFINED;
      return con_signo ? VK_FORMAT_R32_SINT : VK_FORMAT_R32_UINT;
    case 34:  // k_32_32
      if (!entrada_entera) return VK_FORMAT_UNDEFINED;
      return con_signo ? VK_FORMAT_R32G32_SINT : VK_FORMAT_R32G32_UINT;
    case 35:  // k_32_32_32_32
      if (!entrada_entera) return VK_FORMAT_UNDEFINED;
      return con_signo ? VK_FORMAT_R32G32B32A32_SINT : VK_FORMAT_R32G32B32A32_UINT;
    case 36:  // k_32_FLOAT
      return entrada_entera ? VK_FORMAT_R32_UINT : VK_FORMAT_R32_SFLOAT;
    case 37:  // k_32_32_FLOAT
      return entrada_entera ? VK_FORMAT_R32G32_UINT : VK_FORMAT_R32G32_SFLOAT;
    case 57:  // k_32_32_32_FLOAT
      return entrada_entera ? VK_FORMAT_R32G32B32_UINT : VK_FORMAT_R32G32B32_SFLOAT;
    case 38:  // k_32_32_32_32_FLOAT
      return entrada_entera ? VK_FORMAT_R32G32B32A32_UINT : VK_FORMAT_R32G32B32A32_SFLOAT;
    default:
      return VK_FORMAT_UNDEFINED;
  }
}

}  // namespace

bool BuildT3dotmVkVertexInput(const rex::x360::EntradaShader& vs,
                           std::span<const uint32_t> patched_microcode, T3dotmVkVertexInput& input,
                           std::string& error) {
  input = T3dotmVkVertexInput{};
  input.remap.fill(rex::x360::kRemapeoIdentidad);
  error.clear();
  if (patched_microcode.size() != vs.microcodigo.size()) {
    error = "patched VS has a different length from the shader-pack microcode";
    return false;
  }
  uint32_t used_locations = 0;
  for (const rex::x360::ElementoVertice& element : vs.elementos) {
    const size_t code_index = size_t(element.instruccion) * 3;
    if (code_index + 2 >= vs.microcodigo.size()) {
      error = "VS fetch element points outside the microcode";
      return false;
    }
    const uint32_t registro = (vs.microcodigo[code_index] >> 12) & 0x3F;
    const uint32_t original_swizzle = vs.microcodigo[code_index + 1] & 0xFFF;
    size_t match = SIZE_MAX;
    for (const rex::x360::ElementoVertice& other : vs.elementos) {
      const size_t i = size_t(other.instruccion) * 3;
      if (i + 2 >= patched_microcode.size()) {
        error = "patched VS fetch element points outside the microcode";
        return false;
      }
      if (((patched_microcode[i] >> 12) & 0x3F) != registro ||
          (patched_microcode[i] & 0x1F) != 0) {
        continue;
      }
      if (match == SIZE_MAX) match = i;
      if (rex::x360::MascaraEscrita(patched_microcode[i + 1] & 0xFFF) ==
          rex::x360::MascaraEscrita(original_swizzle)) {
        match = i;
        break;
      }
    }
    if (match == SIZE_MAX) {
      error = "VS fetch for a declared vertex element not found in patched microcode";
      return false;
    }
    const uint32_t d0 = patched_microcode[match];
    const uint32_t d1 = patched_microcode[match + 1];
    const uint32_t d2 = patched_microcode[match + 2];
    const uint32_t fetch_slot = ((d0 >> 20) & 0x1F) * 3 + ((d0 >> 25) & 0x3);
    const uint32_t formato = (d1 >> 16) & 0x3F;
    const uint32_t stride = (d2 & 0xFF) * 4;
    const int32_t offset = (int32_t(d2 << 1) >> 9) * 4;
    const int32_t location = rex::x360::UbicacionDeUso(element.uso, element.indice_uso);
    if (location < 0 || location >= 16 || (used_locations & (1u << location))) {
      error = "VS vertex element has no free location " + std::to_string(location);
      return false;
    }
    bool r11g11b10 = false;
    const VkFormat vk_format =
        AttributeFormat(formato, rex::x360::EntradaEntera(element.uso), (d1 >> 12) & 0x1,
                        (d1 >> 13) & 0x1, r11g11b10);
    if (vk_format == VK_FORMAT_UNDEFINED) {
      error = "unsupported guest vertex format " + std::to_string(formato);
      return false;
    }
    if (r11g11b10) input.specialization |= 0x1;
    if (offset < 0 || offset >= (1 << 14)) {
      error = "vertex element offset negative or outside the 14-bit field";
      return false;
    }
    uint32_t binding = 0;
    while (binding < input.binding_count && input.bindings[binding].fetch_slot != fetch_slot) {
      ++binding;
    }
    if (binding == input.binding_count) {
      if (binding >= 16) {
        error = "more than 16 vertex streams";
        return false;
      }
      input.bindings[binding] = {fetch_slot, stride};
      ++input.binding_count;
    } else if (!input.bindings[binding].stride) {
      input.bindings[binding].stride = stride;
    }
    auto& attribute = input.attributes[size_t(location)];
    attribute = T3dotmVkVertexAttribute{};
    attribute.present = true;
    attribute.binding = binding;
    attribute.offset = uint32_t(offset);
    attribute.format = vk_format;
    input.attribute_count = std::max(input.attribute_count, uint32_t(location) + 1);
    input.remap[size_t(location)] =
        rex::x360::CodigoRemapeo(original_swizzle, d1 & 0xFFF);
    used_locations |= 1u << location;
    input.written_mask |= 1u << location;
  }
  input.valid = true;
  return true;
}

}  // namespace t3dotm::vk
