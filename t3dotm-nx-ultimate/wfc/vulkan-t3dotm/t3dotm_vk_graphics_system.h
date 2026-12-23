#pragma once

#include <memory>

namespace rex::system {
class IGraphicsSystem;
}

namespace t3dotm::vk {

// New T3DOTM Vulkan graphics system. It uses VulkanProvider/VulkanPresenter exactly like
// VulkanGraphicsSystem, but its command processor owns a VulkanT3dotmRenderer instead of the generic
// Xenia Vulkan command processor's draw/render-target work.
std::unique_ptr<rex::system::IGraphicsSystem> CreateVulkanT3dotmGraphicsSystem();

}  // namespace t3dotm::vk
