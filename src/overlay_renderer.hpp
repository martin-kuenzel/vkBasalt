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
        OverlayRenderer(LogicalDevice* pLogicalDevice, VkFormat format, VkExtent2D imageExtent, std::vector<VkImage> images, ImFontAtlas* pFonts);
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
            VkCommandBuffer commandBuffer;
            VkFence         fence;
            Buffer          vertexBuffer;
            Buffer          indexBuffer;
        };

        LogicalDevice* pLogicalDevice;
        VkExtent2D     imageExtent;

        std::vector<Frame>         frames;
        std::vector<VkImageView>   imageViews;
        std::vector<VkFramebuffer> framebuffers;

        VkImage        fontImage;
        VkDeviceMemory fontMemory;
        VkImageView    fontImageView;
        VkSampler      sampler;

        VkDescriptorSetLayout descriptorSetLayout;
        VkDescriptorPool      descriptorPool;
        VkDescriptorSet       descriptorSet;
        VkRenderPass          renderPass;
        VkPipelineLayout      pipelineLayout;
        VkPipeline            pipeline;

        void createFontTexture(ImFontAtlas* pFonts);
        void createOverlayRenderPass(VkFormat format);
        void createPipeline(bool convertToLinear);
        bool reserveBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage);
        void destroyBuffer(Buffer& buffer);
        void recordDrawData(const Frame& frame, const ImDrawData* pDrawData);
    };
} // namespace vkBasalt

#endif // OVERLAY_RENDERER_HPP_INCLUDED
