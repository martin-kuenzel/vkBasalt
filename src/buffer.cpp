#include "buffer.hpp"
#include "memory.hpp"

namespace vkBasalt
{
    bool createBuffer(LogicalDevice*        pLogicalDevice,
                      VkDeviceSize          size,
                      VkBufferUsageFlags    usage,
                      VkMemoryPropertyFlags properties,
                      VkBuffer&             buffer,
                      VkDeviceMemory&       bufferMemory)
    {
        buffer       = VK_NULL_HANDLE;
        bufferMemory = VK_NULL_HANDLE;

        VkBufferCreateInfo bufferInfo = {};

        bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size        = size;
        bufferInfo.usage       = usage;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        VkBuffer       newBuffer = VK_NULL_HANDLE;
        VkDeviceMemory newMemory = VK_NULL_HANDLE;
        try
        {
            VkResult result = pLogicalDevice->vkd.CreateBuffer(pLogicalDevice->device, &bufferInfo, nullptr, &buffer);
            ASSERT_VULKAN(result);
            newBuffer = buffer;

            VkMemoryRequirements memRequirements;
            pLogicalDevice->vkd.GetBufferMemoryRequirements(pLogicalDevice->device, buffer, &memRequirements);

            VkMemoryAllocateInfo allocInfo = {};

            allocInfo.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            allocInfo.allocationSize  = memRequirements.size;
            allocInfo.memoryTypeIndex = findMemoryTypeIndex(pLogicalDevice, memRequirements.memoryTypeBits, properties);

            result = pLogicalDevice->vkd.AllocateMemory(pLogicalDevice->device, &allocInfo, nullptr, &bufferMemory);
            ASSERT_VULKAN(result);
            newMemory = bufferMemory;

            result = pLogicalDevice->vkd.BindBufferMemory(pLogicalDevice->device, buffer, bufferMemory, 0);
            ASSERT_VULKAN(result);
            return true;
        }
        catch (const std::exception& e)
        {
            Logger::err(std::string("failed to create a buffer: ") + e.what());
            pLogicalDevice->vkd.DestroyBuffer(pLogicalDevice->device, newBuffer, nullptr);
            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, newMemory, nullptr);
            buffer       = VK_NULL_HANDLE;
            bufferMemory = VK_NULL_HANDLE;
            return false;
        }
    }

} // namespace vkBasalt
