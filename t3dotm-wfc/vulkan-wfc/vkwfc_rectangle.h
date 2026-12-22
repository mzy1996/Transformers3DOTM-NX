// RectangleList (Xenos primitive 8) support for VulkanWfc. Uses the SDK's pure-SPIR-V
// ExpandRectangleShader wrapper (turns 3 guest corners into 6 host vertices for two triangles)
// and builds the matching vulkan vertex-input state (three copies of each guest input record,
// stride tripled, new locations from RectangleShader::inputs).
#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include <rex/x360/shader_entry.h>

#include "vkwfc_vertex_input.h"

namespace t3dotm::vkwfc {

class WfcVkRectangleCache {
 public:
  struct Variant {
    rex::x360::EntradaShader shader;
    std::vector<uint32_t> spirv;
    WfcVkVertexInput input;
  };

  // Returns a stable variant for this original VS, or nullptr when its interface is unsupported.
  Variant* Get(const rex::x360::EntradaShader& original, const WfcVkVertexInput& original_input);
  void Shutdown() { variants_.clear(); }
  size_t size() const { return variants_.size(); }

 private:
  std::unordered_map<const rex::x360::EntradaShader*, std::unique_ptr<Variant>> variants_;
};

}  // namespace t3dotm::vkwfc
