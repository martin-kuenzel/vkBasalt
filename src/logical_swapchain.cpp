#include "logical_swapchain.hpp"

namespace vkBasalt
{
    void LogicalSwapchain::destroy()
    {
        if (imageCount > 0)
        {
            pOverlay.reset();
            effects.clear();
            bypasses.clear();
            finalTransfer.reset();
            scratchTransfer.reset();
            defaultTransfer.reset();

            pLogicalDevice->vkd.FreeCommandBuffers(
                pLogicalDevice->device, pLogicalDevice->commandPool, commandBuffersEffect.size(), commandBuffersEffect.data());
            pLogicalDevice->vkd.FreeCommandBuffers(
                pLogicalDevice->device, pLogicalDevice->commandPool, commandBuffersNoEffect.size(), commandBuffersNoEffect.data());
            Logger::debug("after free commandbuffer");

            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, fakeImageMemory, nullptr);
            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, scratchImageMemory, nullptr);

            for (const auto& ownImages : {fakeImages, scratchImages})
            {
                for (VkImage image : ownImages)
                {
                    pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
                }
            }

            for (unsigned int i = 0; i < imageCount; i++)
            {
                pLogicalDevice->vkd.DestroySemaphore(pLogicalDevice->device, semaphores[i], nullptr);
            }
            Logger::debug("after DestroySemaphore");
        }
    }
} // namespace vkBasalt
