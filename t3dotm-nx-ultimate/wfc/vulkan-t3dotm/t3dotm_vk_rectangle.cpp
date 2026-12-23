#include "t3dotm_vk_rectangle.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <utility>

#include <rex/x360/deko/rectangle_spirv.h>

namespace t3dotm::vk {

T3dotmVkRectangleCache::Variant* T3dotmVkRectangleCache::Get(
    const rex::x360::EntradaShader& original, const T3dotmVkVertexInput& original_input) {
  auto found = variants_.find(&original);
  if (found != variants_.end()) return found->second ? found->second.get() : nullptr;

  const std::vector<uint32_t> original_words(original.spirv.begin(), original.spirv.end());
  rex::x360::RectangleShader expansion =
      rex::x360::ExpandRectangleShader(original_words);
  if (expansion.words.empty()) {
    variants_.emplace(&original, nullptr);
    return nullptr;
  }
  auto variant = std::make_unique<Variant>();
  variant->shader = original;
  variant->spirv = std::move(expansion.words);
  variant->shader.spirv = std::span<const uint32_t>(variant->spirv.data(), variant->spirv.size());

  T3dotmVkVertexInput input = original_input;
  for (uint32_t b = 0; b < input.binding_count; ++b) {
    if (input.bindings[b].stride > 2048 / 3) {
      variants_.emplace(&original, nullptr);
      return nullptr;
    }
    input.bindings[b].stride *= 3;
  }
  // Every real location now comes from the wrapper's three new variables per guest input.
  input.attributes.fill(T3dotmVkVertexAttribute{});
  input.attribute_count = 0;
  bool ok = true;
  for (const auto& mapping : expansion.inputs) {
    const uint32_t original_location = mapping[0];
    if (original_location >= 16 || !original_input.attributes[original_location].present) {
      ok = false;
      break;
    }
    const T3dotmVkVertexAttribute& base = original_input.attributes[original_location];
    if (base.binding >= original_input.binding_count) {
      ok = false;
      break;
    }
    const uint32_t stride = original_input.bindings[base.binding].stride;
    for (uint32_t c = 0; c < 3; ++c) {
      const uint32_t location = mapping[c + 1];
      const uint32_t offset = base.offset + c * stride;
      if (location >= 16 || offset >= (1u << 14)) {
        ok = false;
        break;
      }
      T3dotmVkVertexAttribute& a = input.attributes[location];
      a.present = true;
      a.binding = base.binding;
      a.offset = offset;
      a.format = base.format;
      input.attribute_count = std::max(input.attribute_count, location + 1);
    }
    if (!ok) break;
  }
  if (!ok) {
    variants_.emplace(&original, nullptr);
    return nullptr;
  }
  variant->input = input;
  auto* result = variant.get();
  variants_.emplace(&original, std::move(variant));
  return result;
}

}  // namespace t3dotm::vk
