// Port of RenderDk::CalcularEntrada to Vulkan vertex-input state: for each element of the VS
// fetch layout, find the fetch instruction in the patched VS microcode, get its fetch constant
// slot/stride/offset and the VkFormat, and keep the g_InputRemap code for the shader's $Globals.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

#include <rex/ui/vulkan/api.h>

namespace rex::x360 {
struct EntradaShader;
}

namespace t3dotm::vk {

struct T3dotmVkVertexAttribute {
  bool present = false;
  uint32_t binding = 0;  // index into bindings[]
  uint32_t offset = 0;
  VkFormat format = VK_FORMAT_UNDEFINED;
};

struct T3dotmVkVertexBinding {
  uint32_t fetch_slot = 0;  // guest fetch constant index (0..95)
  uint32_t stride = 0;      // bytes
};

struct T3dotmVkVertexInput {
  std::array<T3dotmVkVertexAttribute, 16> attributes{};
  std::array<T3dotmVkVertexBinding, 16> bindings{};
  std::array<uint32_t, 16> remap{};
  uint32_t attribute_count = 0;  // max location + 1 (for reporting/range)
  uint32_t binding_count = 0;
  uint32_t specialization = 0;   // bit 0: packed 10_11_11 normal (needs VS specialization)
  uint32_t written_mask = 0;     // locations actually bound (same meaning as deko ubicaciones_usadas)
  bool valid = false;
};

bool BuildT3dotmVkVertexInput(const rex::x360::EntradaShader& vertex_shader,
                           std::span<const uint32_t> patched_microcode,
                           T3dotmVkVertexInput& input, std::string& error);

}  // namespace t3dotm::vk
