#include "logical_swapchain.hpp"

#include "command_buffer.hpp"

namespace vkBasalt
{
    void LogicalSwapchain::destroy()
    {
        pOverlay.reset();
        effects.clear();
        bypasses.clear();
        finalTransfer.reset();
        scratchTransfer.reset();
        defaultTransfer.reset();
        effectSettings.clear();
        appliedSettings.clear();

        for (auto commandBuffers : {&commandBuffersEffect, &commandBuffersNoEffect})
        {
            freeCommandBuffers(pLogicalDevice, *commandBuffers);
        }
        Logger::debug("after free commandbuffer");

        for (auto memory : {&fakeImageMemory, &scratchImageMemory})
        {
            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, *memory, nullptr);
            *memory = VK_NULL_HANDLE;
        }

        for (auto ownImages : {&fakeImages, &scratchImages})
        {
            for (VkImage image : *ownImages)
            {
                pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
            }
            ownImages->clear();
        }

        for (VkSemaphore semaphore : semaphores)
        {
            pLogicalDevice->vkd.DestroySemaphore(pLogicalDevice->device, semaphore, nullptr);
        }
        semaphores.clear();
        Logger::debug("after DestroySemaphore");
    }
} // namespace vkBasalt
