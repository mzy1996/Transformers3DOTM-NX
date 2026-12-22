#pragma once

#include <filesystem>
#include <string>

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vkwfc {

// P2: the first real WFC-shader draw in the new Vulkan path.
// Uses the real final-composition VS 91EEC5FA665F89DA + PS EFD0F9A0A37C7C7B (PS spec 0x8200) from
// t3dotm-shaders.bin, our own descriptor sets (4 dummy 1x1 textures, 4 samplers, 3 dynamic UBOs),
// a synthetic full-screen triangle and a 64x64 RGBA8 target. Dummy texture/UBO values do not recreate
// the game image; success is that the real shader draw covers target pixels and reads back.
bool RunWfcFinalDrawTest(const rex::ui::vulkan::VulkanDevice* device,
                         const std::filesystem::path& pack_path, std::string& report);

}  // namespace t3dotm::vkwfc
