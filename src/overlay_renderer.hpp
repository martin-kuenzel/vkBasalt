#ifndef OVERLAY_RENDERER_HPP_INCLUDED
#define OVERLAY_RENDERER_HPP_INCLUDED

#include <vector>

#include "vulkan_include.hpp"

#include "logical_device.hpp"

struct ImDrawData;
struct ImFontAtlas;

namespace vkBasalt
{
    // Draws the output of Dear ImGui on top of the images of a swapchain
    class OverlayRenderer
    {
    public:
        // The format has to be usable for views of the images
        OverlayRenderer(LogicalDevice* pLogicalDevice, VkFormat viewFormat, VkExtent2D imageExtent, std::vector<VkImage> images, ImFontAtlas* pFonts);
        OverlayRenderer(const OverlayRenderer&)            = delete;
        OverlayRenderer& operator=(const OverlayRenderer&) = delete;
        ~OverlayRenderer();

        // Expects the image in VK_IMAGE_LAYOUT_PRESENT_SRC_KHR and leaves it like that.
        // The returned command buffer has to be submitted once, together with the fence.
        // Returns VK_NULL_HANDLE if there is nothing to submit.
        VkCommandBuffer render(uint32_t imageIndex, const ImDrawData* pDrawData, VkFence& fence);

    private:
        struct Buffer
        {
            VkBuffer       buffer = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            VkDeviceSize   size   = 0;
            void*          pData  = nullptr;
        };

        // everything that is in use until the fence is signaled
        struct Frame
        {
            VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
            VkFence         fence         = VK_NULL_HANDLE;
            Buffer          vertexBuffer;
            Buffer          indexBuffer;
        };

        LogicalDevice* pLogicalDevice;
        VkExtent2D     imageExtent;

        std::vector<Frame>         frames;
        std::vector<VkImageView>   imageViews;
        std::vector<VkFramebuffer> framebuffers;

        VkImage        fontImage     = VK_NULL_HANDLE;
        VkDeviceMemory fontMemory    = VK_NULL_HANDLE;
        VkImageView    fontImageView = VK_NULL_HANDLE;
        VkSampler      sampler       = VK_NULL_HANDLE;

        VkDescriptorSetLayout descriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool      descriptorPool      = VK_NULL_HANDLE;
        VkDescriptorSet       descriptorSet       = VK_NULL_HANDLE;
        VkRenderPass          renderPass          = VK_NULL_HANDLE;
        VkPipelineLayout      pipelineLayout      = VK_NULL_HANDLE;
        VkPipeline            pipeline            = VK_NULL_HANDLE;

        void destroy();
        void createFontTexture(ImFontAtlas* pFonts);
        void createOverlayRenderPass(VkFormat format);
        void createPipeline(bool convertToLinear);
        void reserveBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage);
        void destroyBuffer(Buffer& buffer);
        void recordDrawData(const Frame& frame, const ImDrawData* pDrawData);
    };
} // namespace vkBasalt

#endif // OVERLAY_RENDERER_HPP_INCLUDED
