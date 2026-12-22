// VulkanWfc: loader for the current T3DOTM WFC shader pack (WFCS v1, 251 shaders).
// The SPIR-V in the pack is the DXC output of the translated HLSL used by the deko3d WFC path,
// so the Vulkan rewrite can use it directly without the old Xenia runtime SPIR-V translator.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/x360/shader_entry.h>

namespace t3dotm::vkwfc {

struct PackedShader {
  rex::x360::EntradaShader entry;
  std::vector<uint32_t> spirv;  // kept alive for entry.spirv
};

struct ShaderPack {
  std::vector<PackedShader> pixel_shaders;
  std::vector<PackedShader> vertex_shaders;
  std::unordered_map<uint64_t, uint32_t> pixel_index;
  std::unordered_map<uint64_t, uint32_t> vertex_index;
  // Number of vertex shaders whose DXC-generated implicit $Globals uniform (originally set 0
  // binding 0, same slot as g_S0_Textura in pixel shaders) was relocated to set 2 binding 0.
  uint32_t relocated_global_uniforms = 0;

  const PackedShader* Find(bool pixel, uint64_t key) const {
    const auto& index = pixel ? pixel_index : vertex_index;
    const auto& list = pixel ? pixel_shaders : vertex_shaders;
    const auto it = index.find(key);
    return it == index.end() ? nullptr : &list[it->second];
  }
};

// Returns false on any malformed/short/invalid pack; error receives a diagnostic.
bool LoadShaderPack(const std::filesystem::path& path, ShaderPack& out, std::string& error);

}  // namespace t3dotm::vkwfc
