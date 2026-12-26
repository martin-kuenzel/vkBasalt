#ifndef VULKAN_INCLUDE_HPP_INCLUDED
#define VULKAN_INCLUDE_HPP_INCLUDED

#define VK_NO_PROTOTYPES

#pragma GCC system_header
#include "vulkan/vulkan.h"
#include "vulkan/vk_layer.h"

#include <stdexcept>
#include <string>

#include "logger.hpp"

#ifndef ASSERT_VULKAN
#define ASSERT_VULKAN(val) \
    if (VkResult assertedResult = (val); assertedResult != VK_SUCCESS) \
    { \
        throw ::vkBasalt::VulkanError(assertedResult, __FILE__, __LINE__); \
    }
#endif
namespace vkBasalt
{
    inline std::string vkResultToString(VkResult result)
    {
        switch (result)
        {
            case VK_ERROR_OUT_OF_HOST_MEMORY: return "out of memory";
            case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "out of video memory";
            case VK_ERROR_DEVICE_LOST: return "graphics device lost";
            case VK_ERROR_FEATURE_NOT_PRESENT: return "graphics feature not supported";
            case VK_ERROR_EXTENSION_NOT_PRESENT: return "graphics extension not supported";
            case VK_ERROR_FORMAT_NOT_SUPPORTED: return "image format not supported";
            default: return "Vulkan error " + std::to_string(result);
        }
    }

    // A Vulkan call made by vkBasalt itself failed
    class VulkanError : public std::runtime_error
    {
    public:
        VulkanError(VkResult result, const std::string& file, int line) :
            std::runtime_error(vkResultToString(result) + " at " + file.substr(file.find_last_of('/') + 1) + ":" + std::to_string(line)),
            result(result)
        {
        }

        const VkResult result;
    };

    template<typename DispatchableType, typename SuperDispatchableType>
    inline void initializeDispatchTable(DispatchableType dispatchableObject, SuperDispatchableType source)
    {
        *reinterpret_cast<void**>(dispatchableObject) = *reinterpret_cast<void**>(source);
    }
} // namespace vkBasalt

#endif // VULKAN_INCLUDE_HPP_INCLUDED
