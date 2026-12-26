#ifndef LOGICAL_DEVICE_HPP_INCLUDED
#define LOGICAL_DEVICE_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>

#include "vulkan_include.hpp"
#include "vkdispatch.hpp"

namespace vkBasalt
{
    struct LogicalDevice
    {
        DeviceDispatch           vkd;
        InstanceDispatch         vki;
        VkDevice                 device;
        VkPhysicalDevice         physicalDevice;
        VkInstance               instance;
        VkQueue                  queue                       = VK_NULL_HANDLE;
        uint32_t                 queueFamilyIndex            = 0;
        VkCommandPool            commandPool                 = VK_NULL_HANDLE;
        bool                     supportsMutableFormat       = false;
        bool                     supportsImageFormatList     = false;
        bool                     supportsImageGatherExtended = true;
        bool                     passThrough                 = false; // no effects on this device, all calls are just forwarded
        std::vector<VkImage>     depthImages;
        std::vector<VkFormat>    depthFormats;    // same order as depthImages
        std::vector<VkImageView> depthImageViews; // same order as depthImages, VK_NULL_HANDLE as long as no memory is bound to the image
    };
} // namespace vkBasalt

#endif // LOGICAL_DEVICE_HPP_INCLUDED
