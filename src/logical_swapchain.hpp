#ifndef LOGICAL_SWAPCHAIN_HPP_INCLUDED
#define LOGICAL_SWAPCHAIN_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <memory>

#include "effect.hpp"
#include "effect_settings.hpp"
#include "overlay.hpp"

#include "vulkan_include.hpp"

#include "logical_device.hpp"

namespace vkBasalt
{
    // for each swapchain, we have the Images and the other stuff we need to execute the compute shader
    struct LogicalSwapchain
    {
        LogicalDevice*                       pLogicalDevice;
        VkSwapchainCreateInfoKHR             swapchainCreateInfo; // without the pNext chain of the application
        std::vector<uint32_t>                queueFamilyIndices;  // used by the swapchainCreateInfo
        VkExtent2D                           imageExtent;
        VkFormat                             format;
        std::vector<VkFormat>                appFormats;            // that the application wants to use for the images, if it said so
        bool                                 mutableFormat = false; // effects can directly write to the swapchain images
        bool                                 passThrough   = false; // no effects, the application uses the real swapchain images
        uint32_t                             imageCount    = 0;
        std::vector<VkImage>                 images;
        std::vector<VkImage>                 fakeImages;
        std::vector<VkCommandBuffer>         commandBuffersEffect;
        std::vector<VkCommandBuffer>         commandBuffersNoEffect;
        std::vector<VkSemaphore>             semaphores;
        std::vector<std::shared_ptr<Effect>> effects;        // same index as in the EffectState, null if it isn't loaded or doesn't work
        std::vector<std::shared_ptr<Effect>> bypasses;       // copy the input to the output for configured effects that are turned off
        std::shared_ptr<Effect>              finalTransfer;  // copies the result to the swapchain, null if the effects draw to it
        uint64_t                             effectRevision = 0; // the EffectState revision that commandBuffersEffect was written for
        std::shared_ptr<Effect>              defaultTransfer;
        VkDeviceMemory                       fakeImageMemory = VK_NULL_HANDLE;
        std::unique_ptr<Overlay>             pOverlay; // created when it is opened for the first time

        // Every extra effect reads a copy of the current image and replaces the original.
        // The images for that copy are shared by all of them and created when the first one is turned on.
        bool                    supportsExtraEffects = false;
        std::vector<VkImage>    scratchImages;
        VkDeviceMemory          scratchImageMemory = VK_NULL_HANDLE;
        std::shared_ptr<Effect> scratchTransfer;

        std::vector<std::vector<EffectSetting>> effectSettings;  // same index as effects, empty if it isn't loaded
        std::vector<std::vector<double>>        appliedSettings; // the values that the effects currently use
        SettingsThrottle                        settingsThrottle;

        // Destroys everything that is needed to apply the effects, can be called at any point of the setup
        void destroy();
    };
} // namespace vkBasalt

#endif // LOGICAL_SWAPCHAIN_HPP_INCLUDED
