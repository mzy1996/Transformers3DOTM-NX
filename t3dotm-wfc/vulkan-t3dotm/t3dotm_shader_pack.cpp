#include "t3dotm_shader_pack.h"

#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <span>

#include <xxhash.h>

namespace t3dotm::vk {
namespace {

constexpr std::array<char, 8> kPackSignature{'W', 'F', 'C', 'S', 1, 0, 0, 0};
constexpr uint64_t kPackLimit = 32 * 1024 * 1024;
constexpr uint32_t kOpName = 5;
constexpr uint32_t kOpDecorate = 71;
constexpr uint32_t kDecorationDescriptorSet = 34;

// DXC maps HLSL's translation-unit global `g_ManualesR0` to an implicit $Globals cbuffer at
// descriptor set 0 binding 0. Every pixel shader uses set 0 binding 0 for g_S0_Textura, so one
// VkPipelineLayout cannot give that slot both types. Relocate the decoration of the $Globals
// variable to the otherwise unused set 2 binding 0 (the variable itself is only uniform storage,
// struct { uint g_ManualesR0; }). The shader pack on disk stays untouched for the deko3d path.
bool RelocateImplicitGlobals(std::vector<uint32_t>& spirv, bool& relocated, std::string& error) {
  relocated = false;
  uint32_t globals_variable = 0;
  size_t i = 5;
  while (i < spirv.size()) {
    const uint32_t word_count = spirv[i] >> 16;
    const uint32_t opcode = spirv[i] & 0xFFFF;
    if (!word_count || i + word_count > spirv.size()) {
      error = "malformed SPIR-V instruction while looking for $Globals";
      return false;
    }
    if (opcode == kOpName && word_count >= 3) {
      const char* name = reinterpret_cast<const char*>(&spirv[i + 2]);
      const size_t max_bytes = size_t(word_count - 2) * 4;
      size_t length = 0;
      while (length < max_bytes && name[length]) ++length;
      if (length == 8 && std::memcmp(name, "$Globals", 8) == 0) {
        globals_variable = spirv[i + 1];
        break;
      }
    }
    i += word_count;
  }
  if (!globals_variable) return true;

  bool found_set = false;
  i = 5;
  while (i < spirv.size()) {
    const uint32_t word_count = spirv[i] >> 16;
    const uint32_t opcode = spirv[i] & 0xFFFF;
    if (!word_count || i + word_count > spirv.size()) {
      error = "malformed SPIR-V instruction while relocating $Globals";
      return false;
    }
    if (opcode == kOpDecorate && word_count >= 4 && spirv[i + 1] == globals_variable &&
        spirv[i + 2] == kDecorationDescriptorSet) {
      if (spirv[i + 3] != 0) {
        error = "$Globals is not at descriptor set 0; refusing to relocate";
        return false;
      }
      spirv[i + 3] = 2;
      found_set = true;
    }
    i += word_count;
  }
  if (!found_set) {
    error = "$Globals has no DescriptorSet decoration";
    return false;
  }
  relocated = true;
  return true;
}

}  // namespace

bool LoadShaderPack(const std::filesystem::path& path, ShaderPack& out, std::string& error) {
  out = ShaderPack{};
  if constexpr (std::endian::native != std::endian::little) {
    error = "T3DOTM shader packs are little-endian";
    return false;
  }

  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file) {
    error = "cannot open shader pack";
    return false;
  }
  const std::streamoff file_length = file.tellg();
  if (file_length < std::streamoff(kPackSignature.size()) ||
      file_length > std::streamoff(kPackLimit)) {
    error = "shader pack size out of range";
    return false;
  }
  uint64_t remaining = static_cast<uint64_t>(file_length);
  file.seekg(0);
  const auto read = [&](void* data, size_t size) {
    if (size > remaining) return false;
    if (!file.read(static_cast<char*>(data), static_cast<std::streamsize>(size))) return false;
    remaining -= size;
    return true;
  };

  std::array<char, kPackSignature.size()> signature{};
  if (!read(signature.data(), signature.size()) || signature != kPackSignature) {
    error = "bad WFCS signature";
    return false;
  }

  while (remaining) {
    std::array<uint32_t, 7> metadata{};
    uint64_t hash = 0;
    if (!read(metadata.data(), sizeof(metadata)) || !read(&hash, sizeof(hash))) {
      error = "truncated shader metadata";
      return false;
    }
    const uint32_t pixel = metadata[0], xenos_dwords = metadata[1], spirv_dwords = metadata[2],
                   elements = metadata[3], samplers = metadata[4], outputs = metadata[5],
                   kills = metadata[6];
    if (pixel > 1 || !xenos_dwords || xenos_dwords > 0xFFFF || xenos_dwords % 3 ||
        spirv_dwords < 5 ||
        (uint64_t(xenos_dwords) + spirv_dwords + elements + samplers) * 4 > remaining ||
        elements > 16 || samplers > 16 || outputs > 31 || (pixel && elements)) {
      error = "invalid shader metadata sizes";
      return false;
    }
    if ((pixel ? out.pixel_index : out.vertex_index).contains(hash)) {
      error = "duplicate shader key in pack";
      return false;
    }

    PackedShader shader;
    auto& entry = shader.entry;
    entry.vertices = pixel == 0;
    entry.numero = static_cast<uint32_t>(pixel ? out.pixel_shaders.size()
                                               : out.vertex_shaders.size());
    entry.huella = hash;
    entry.salidas = outputs;
    entry.kills = kills;
    entry.descarta = kills > 1;

    for (uint32_t i = 0; i < elements; ++i) {
      uint32_t element = 0;
      if (!read(&element, sizeof(element)) || (element & 0xFFFF) >= xenos_dwords / 3) {
        error = "invalid vertex element metadata";
        return false;
      }
      entry.elementos.push_back(
          {uint16_t(element), uint8_t(element >> 16), uint8_t(element >> 24)});
    }
    for (uint32_t i = 0; i < samplers; ++i) {
      uint16_t sampler[2] = {};
      if (!read(sampler, sizeof(sampler)) || sampler[0] >= 16 || sampler[1] < 12 ||
          sampler[1] > 14) {
        error = "invalid sampler metadata";
        return false;
      }
      entry.samplers.push_back({sampler[0], sampler[1], false});
    }

    entry.microcodigo.resize(xenos_dwords);
    shader.spirv.resize(spirv_dwords);
    if (!read(entry.microcodigo.data(), entry.microcodigo.size() * sizeof(uint32_t)) ||
        XXH3_64bits(entry.microcodigo.data(), entry.microcodigo.size() * sizeof(uint32_t)) !=
            hash ||
        !read(shader.spirv.data(), shader.spirv.size() * sizeof(uint32_t)) ||
        shader.spirv[0] != 0x07230203u) {
      error = "microcode hash or SPIR-V magic mismatch";
      return false;
    }
    bool relocated = false;
    if (!RelocateImplicitGlobals(shader.spirv, relocated, error)) return false;
    if (relocated) ++out.relocated_global_uniforms;
    for (auto& word : entry.microcodigo) word = std::byteswap(word);
    entry.spirv = std::span<const uint32_t>(shader.spirv.data(), shader.spirv.size());

    if (pixel) {
      const uint32_t index = static_cast<uint32_t>(out.pixel_shaders.size());
      out.pixel_index.emplace(hash, index);
      out.pixel_shaders.push_back(std::move(shader));
    } else {
      const uint32_t index = static_cast<uint32_t>(out.vertex_shaders.size());
      out.vertex_index.emplace(hash, index);
      out.vertex_shaders.push_back(std::move(shader));
    }
  }

  if (out.pixel_shaders.empty() || out.vertex_shaders.empty()) {
    error = "shader pack missing a stage";
    return false;
  }
  return true;
}

}  // namespace t3dotm::vk
