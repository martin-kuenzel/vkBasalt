#include "overlay_renderer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>

#include "imgui.h"

#include "buffer.hpp"
#include "command_buffer.hpp"
#include "descriptor_set.hpp"
#include "format.hpp"
#include "framebuffer.hpp"
#include "image.hpp"
#include "image_view.hpp"
#include "sampler.hpp"
#include "shader.hpp"
#include "shader_sources.hpp"
#include "util.hpp"

namespace vkBasalt
{
    OverlayRenderer::OverlayRenderer(LogicalDevice*       pLogicalDevice,
                                     VkFormat             viewFormat,
                                     VkExtent2D           imageExtent,
                                     std::vector<VkImage> images,
                                     ImFontAtlas*         pFonts) : pLogicalDevice(pLogicalDevice), imageExtent(imageExtent)
    {
        try
        {
            createFontTexture(pFonts);
            createOverlayRenderPass(viewFormat);
            createPipeline(isSRGB(viewFormat));

            imageViews   = createImageViews(pLogicalDevice, viewFormat, images);
            framebuffers = createFramebuffers(pLogicalDevice, renderPass, imageExtent, {imageViews});

            frames.resize(images.size());
            std::vector<VkCommandBuffer> commandBuffers = allocateCommandBuffer(pLogicalDevice, images.size());
            for (size_t i = 0; i < frames.size(); i++)
            {
                frames[i].commandBuffer = commandBuffers[i];
            }
            for (Frame& frame : frames)
            {
                VkFenceCreateInfo fenceCreateInfo = {};

                fenceCreateInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                fenceCreateInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

                VkFence  fence;
                VkResult result = pLogicalDevice->vkd.CreateFence(pLogicalDevice->device, &fenceCreateInfo, nullptr, &fence);
                ASSERT_VULKAN(result);
                frame.fence = fence;
            }
        }
        catch (...)
        {
            // the destructor isn't called if the constructor fails
            destroy();
            throw;
        }
        Logger::debug("created OverlayRenderer");
    }

    OverlayRenderer::~OverlayRenderer()
    {
        // the last frames might still be rendering
        pLogicalDevice->vkd.QueueWaitIdle(pLogicalDevice->queue);
        destroy();
    }

    void OverlayRenderer::destroy()
    {
        for (Frame& frame : frames)
        {
            destroyBuffer(frame.vertexBuffer);
            destroyBuffer(frame.indexBuffer);
            pLogicalDevice->vkd.DestroyFence(pLogicalDevice->device, frame.fence, nullptr);
            if (frame.commandBuffer)
                pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device, pLogicalDevice->commandPool, 1, &frame.commandBuffer);
        }
        for (VkFramebuffer framebuffer : framebuffers)
        {
            pLogicalDevice->vkd.DestroyFramebuffer(pLogicalDevice->device, framebuffer, nullptr);
        }
        for (VkImageView imageView : imageViews)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, imageView, nullptr);
        }
        pLogicalDevice->vkd.DestroyPipeline(pLogicalDevice->device, pipeline, nullptr);
        pLogicalDevice->vkd.DestroyPipelineLayout(pLogicalDevice->device, pipelineLayout, nullptr);
        pLogicalDevice->vkd.DestroyRenderPass(pLogicalDevice->device, renderPass, nullptr);
        pLogicalDevice->vkd.DestroyDescriptorPool(pLogicalDevice->device, descriptorPool, nullptr);
        pLogicalDevice->vkd.DestroyDescriptorSetLayout(pLogicalDevice->device, descriptorSetLayout, nullptr);
        pLogicalDevice->vkd.DestroySampler(pLogicalDevice->device, sampler, nullptr);
        pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, fontImageView, nullptr);
        pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, fontImage, nullptr);
        pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, fontMemory, nullptr);
    }

    void OverlayRenderer::createFontTexture(ImFontAtlas* pFonts)
    {
        unsigned char* pixels;
        int            width;
        int            height;
        pFonts->GetTexDataAsRGBA32(&pixels, &width, &height);

        VkExtent3D extent = {uint32_t(width), uint32_t(height), 1};

        fontImage = createImages(pLogicalDevice,
                                 1,
                                 extent,
                                 VK_FORMAT_R8G8B8A8_UNORM,
                                 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                 fontMemory)[0];
        if (!fontImage || !uploadToImage(pLogicalDevice, fontImage, extent, width * height * 4, pixels))
            throw std::runtime_error("there is not enough graphics memory for the font");
        fontImageView = createImageViews(pLogicalDevice, VK_FORMAT_R8G8B8A8_UNORM, {fontImage})[0];
        sampler       = createSampler(pLogicalDevice);

        descriptorSetLayout = createImageSamplerDescriptorSetLayout(pLogicalDevice, 1);
        descriptorPool      = createDescriptorPool(pLogicalDevice, {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}});
        descriptorSet =
            allocateAndWriteImageSamplerDescriptorSets(pLogicalDevice, descriptorPool, descriptorSetLayout, {sampler}, {{fontImageView}})[0];
    }

    void OverlayRenderer::createOverlayRenderPass(VkFormat format)
    {
        VkAttachmentDescription attachmentDescription = {};

        attachmentDescription.format         = format;
        attachmentDescription.samples        = VK_SAMPLE_COUNT_1_BIT;
        attachmentDescription.loadOp         = VK_ATTACHMENT_LOAD_OP_LOAD;
        attachmentDescription.storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
        attachmentDescription.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachmentDescription.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachmentDescription.initialLayout  = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        attachmentDescription.finalLayout    = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

        VkAttachmentReference attachmentReference = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};

        VkSubpassDescription subpassDescription = {};

        subpassDescription.pipelineBindPoint    = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpassDescription.colorAttachmentCount = 1;
        subpassDescription.pColorAttachments    = &attachmentReference;

        // The image was written before by either an effect or a copy
        VkSubpassDependency subpassDependency = {};

        subpassDependency.srcSubpass    = VK_SUBPASS_EXTERNAL;
        subpassDependency.dstSubpass    = 0;
        subpassDependency.srcStageMask  = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        subpassDependency.dstStageMask  = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        subpassDependency.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        subpassDependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo renderPassCreateInfo = {};

        renderPassCreateInfo.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        renderPassCreateInfo.attachmentCount = 1;
        renderPassCreateInfo.pAttachments    = &attachmentDescription;
        renderPassCreateInfo.subpassCount    = 1;
        renderPassCreateInfo.pSubpasses      = &subpassDescription;
        renderPassCreateInfo.dependencyCount = 1;
        renderPassCreateInfo.pDependencies   = &subpassDependency;

        VkRenderPass newRenderPass;
        VkResult     result = pLogicalDevice->vkd.CreateRenderPass(pLogicalDevice->device, &renderPassCreateInfo, nullptr, &newRenderPass);
        ASSERT_VULKAN(result);
        renderPass = newRenderPass;
    }

    void OverlayRenderer::createPipeline(bool convertToLinear)
    {
        // scale and translate
        VkPushConstantRange pushConstantRange = {VK_SHADER_STAGE_VERTEX_BIT, 0, 4 * sizeof(float)};

        VkPipelineLayoutCreateInfo pipelineLayoutCreateInfo = {};

        pipelineLayoutCreateInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pipelineLayoutCreateInfo.setLayoutCount         = 1;
        pipelineLayoutCreateInfo.pSetLayouts            = &descriptorSetLayout;
        pipelineLayoutCreateInfo.pushConstantRangeCount = 1;
        pipelineLayoutCreateInfo.pPushConstantRanges    = &pushConstantRange;

        VkPipelineLayout newLayout;
        VkResult         result = pLogicalDevice->vkd.CreatePipelineLayout(pLogicalDevice->device, &pipelineLayoutCreateInfo, nullptr, &newLayout);
        ASSERT_VULKAN(result);
        pipelineLayout = newLayout;

        VkShaderModule vertexModule   = VK_NULL_HANDLE;
        VkShaderModule fragmentModule = VK_NULL_HANDLE;
        ScopeGuard     destroyModules([&]() {
            pLogicalDevice->vkd.DestroyShaderModule(pLogicalDevice->device, vertexModule, nullptr);
            pLogicalDevice->vkd.DestroyShaderModule(pLogicalDevice->device, fragmentModule, nullptr);
        });
        createShaderModule(pLogicalDevice, overlay_vert, &vertexModule);
        createShaderModule(pLogicalDevice, overlay_frag, &fragmentModule);

        int32_t                  specializationData     = convertToLinear;
        VkSpecializationMapEntry specializationMapEntry = {0, 0, sizeof(int32_t)};
        VkSpecializationInfo     specializationInfo     = {1, &specializationMapEntry, sizeof(int32_t), &specializationData};

        VkPipelineShaderStageCreateInfo shaderStages[2] = {};

        shaderStages[0].sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        shaderStages[0].stage               = VK_SHADER_STAGE_VERTEX_BIT;
        shaderStages[0].module              = vertexModule;
        shaderStages[0].pName               = "main";
        shaderStages[1].sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        shaderStages[1].stage               = VK_SHADER_STAGE_FRAGMENT_BIT;
        shaderStages[1].module              = fragmentModule;
        shaderStages[1].pName               = "main";
        shaderStages[1].pSpecializationInfo = &specializationInfo;

        VkVertexInputBindingDescription   binding       = {0, sizeof(ImDrawVert), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attributes[3] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ImDrawVert, pos)},
                                                           {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ImDrawVert, uv)},
                                                           {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(ImDrawVert, col)}};

        VkPipelineVertexInputStateCreateInfo vertexInput = {};

        vertexInput.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertexInput.vertexBindingDescriptionCount   = 1;
        vertexInput.pVertexBindingDescriptions      = &binding;
        vertexInput.vertexAttributeDescriptionCount = 3;
        vertexInput.pVertexAttributeDescriptions    = attributes;

        VkPipelineInputAssemblyStateCreateInfo inputAssembly = {};

        inputAssembly.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkViewport viewport = {0.0f, 0.0f, float(imageExtent.width), float(imageExtent.height), 0.0f, 1.0f};

        VkPipelineViewportStateCreateInfo viewportState = {};

        viewportState.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1;
        viewportState.pViewports    = &viewport;
        viewportState.scissorCount  = 1;

        VkPipelineRasterizationStateCreateInfo rasterization = {};

        rasterization.sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rasterization.polygonMode = VK_POLYGON_MODE_FILL;
        rasterization.cullMode    = VK_CULL_MODE_NONE;
        rasterization.frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterization.lineWidth   = 1.0f;

        VkPipelineMultisampleStateCreateInfo multisample = {};

        multisample.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineColorBlendAttachmentState blendAttachment = {};

        blendAttachment.blendEnable         = VK_TRUE;
        blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.colorBlendOp        = VK_BLEND_OP_ADD;
        blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.alphaBlendOp        = VK_BLEND_OP_ADD;
        blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

        VkPipelineColorBlendStateCreateInfo colorBlend = {};

        colorBlend.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        colorBlend.attachmentCount = 1;
        colorBlend.pAttachments    = &blendAttachment;

        VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_SCISSOR};

        VkPipelineDynamicStateCreateInfo dynamicState = {};

        dynamicState.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamicState.dynamicStateCount = 1;
        dynamicState.pDynamicStates    = dynamicStates;

        VkGraphicsPipelineCreateInfo pipelineCreateInfo = {};

        pipelineCreateInfo.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineCreateInfo.stageCount          = 2;
        pipelineCreateInfo.pStages             = shaderStages;
        pipelineCreateInfo.pVertexInputState   = &vertexInput;
        pipelineCreateInfo.pInputAssemblyState = &inputAssembly;
        pipelineCreateInfo.pViewportState      = &viewportState;
        pipelineCreateInfo.pRasterizationState = &rasterization;
        pipelineCreateInfo.pMultisampleState   = &multisample;
        pipelineCreateInfo.pColorBlendState    = &colorBlend;
        pipelineCreateInfo.pDynamicState       = &dynamicState;
        pipelineCreateInfo.layout              = pipelineLayout;
        pipelineCreateInfo.renderPass          = renderPass;

        // the pipeline is null if it fails
        result = pLogicalDevice->vkd.CreateGraphicsPipelines(pLogicalDevice->device, VK_NULL_HANDLE, 1, &pipelineCreateInfo, nullptr, &pipeline);
        ASSERT_VULKAN(result);
    }

    void OverlayRenderer::reserveBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage)
    {
        if (buffer.size >= size)
            return;

        destroyBuffer(buffer);

        // some room to grow, so that it isn't allocated again for every small change
        size = std::max<VkDeviceSize>(size * 2, 64 * 1024);
        if (!createBuffer(pLogicalDevice,
                          size,
                          usage,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                          buffer.buffer,
                          buffer.memory))
            throw std::runtime_error("there is not enough graphics memory");
        VkResult result = pLogicalDevice->vkd.MapMemory(pLogicalDevice->device, buffer.memory, 0, VK_WHOLE_SIZE, 0, &buffer.pData);
        ASSERT_VULKAN(result);

        buffer.size = size;
    }

    void OverlayRenderer::destroyBuffer(Buffer& buffer)
    {
        // freeing the memory also unmaps it
        pLogicalDevice->vkd.DestroyBuffer(pLogicalDevice->device, buffer.buffer, nullptr);
        pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, buffer.memory, nullptr);
        buffer = {};
    }

    VkCommandBuffer OverlayRenderer::render(uint32_t imageIndex, const ImDrawData* pDrawData, VkFence& fence)
    {
        Frame& frame = frames[imageIndex];

        if (!pDrawData || pDrawData->TotalIdxCount == 0)
            return VK_NULL_HANDLE;

        // The image was acquired again, so this returns immediately most of the time
        const uint64_t oneSecond = 1000000000;
        if (pLogicalDevice->vkd.WaitForFences(pLogicalDevice->device, 1, &frame.fence, VK_TRUE, oneSecond) != VK_SUCCESS)
        {
            Logger::warn("the last overlay is still in use, skipping a frame");
            return VK_NULL_HANDLE;
        }

        reserveBuffer(frame.vertexBuffer, pDrawData->TotalVtxCount * sizeof(ImDrawVert), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        reserveBuffer(frame.indexBuffer, pDrawData->TotalIdxCount * sizeof(ImDrawIdx), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);

        ImDrawVert* pVertices = static_cast<ImDrawVert*>(frame.vertexBuffer.pData);
        ImDrawIdx*  pIndices  = static_cast<ImDrawIdx*>(frame.indexBuffer.pData);
        for (const ImDrawList* pDrawList : pDrawData->CmdLists)
        {
            std::memcpy(pVertices, pDrawList->VtxBuffer.Data, pDrawList->VtxBuffer.Size * sizeof(ImDrawVert));
            std::memcpy(pIndices, pDrawList->IdxBuffer.Data, pDrawList->IdxBuffer.Size * sizeof(ImDrawIdx));
            pVertices += pDrawList->VtxBuffer.Size;
            pIndices += pDrawList->IdxBuffer.Size;
        }

        VkCommandBufferBeginInfo beginInfo = {};

        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

        // also resets the command buffer
        VkResult result = pLogicalDevice->vkd.BeginCommandBuffer(frame.commandBuffer, &beginInfo);
        ASSERT_VULKAN(result);

        VkRenderPassBeginInfo renderPassBeginInfo = {};

        renderPassBeginInfo.sType             = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        renderPassBeginInfo.renderPass        = renderPass;
        renderPassBeginInfo.framebuffer       = framebuffers[imageIndex];
        renderPassBeginInfo.renderArea.extent = imageExtent;

        pLogicalDevice->vkd.CmdBeginRenderPass(frame.commandBuffer, &renderPassBeginInfo, VK_SUBPASS_CONTENTS_INLINE);
        recordDrawData(frame, pDrawData);
        pLogicalDevice->vkd.CmdEndRenderPass(frame.commandBuffer);

        result = pLogicalDevice->vkd.EndCommandBuffer(frame.commandBuffer);
        ASSERT_VULKAN(result);

        result = pLogicalDevice->vkd.ResetFences(pLogicalDevice->device, 1, &frame.fence);
        ASSERT_VULKAN(result);
        fence = frame.fence;
        return frame.commandBuffer;
    }

    void OverlayRenderer::recordDrawData(const Frame& frame, const ImDrawData* pDrawData)
    {
        VkCommandBuffer commandBuffer = frame.commandBuffer;
        VkDeviceSize    offset        = 0;

        pLogicalDevice->vkd.CmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        pLogicalDevice->vkd.CmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &descriptorSet, 0, nullptr);
        pLogicalDevice->vkd.CmdBindVertexBuffers(commandBuffer, 0, 1, &frame.vertexBuffer.buffer, &offset);
        pLogicalDevice->vkd.CmdBindIndexBuffer(
            commandBuffer, frame.indexBuffer.buffer, 0, sizeof(ImDrawIdx) == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);

        // pixels to normalized device coordinates
        const float pushConstants[4] = {2.0f / imageExtent.width, 2.0f / imageExtent.height, -1.0f, -1.0f};
        pLogicalDevice->vkd.CmdPushConstants(commandBuffer, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pushConstants), pushConstants);

        uint32_t vertexOffset = 0;
        uint32_t indexOffset  = 0;
        for (const ImDrawList* pDrawList : pDrawData->CmdLists)
        {
            for (const ImDrawCmd& cmd : pDrawList->CmdBuffer)
            {
                // the overlay doesn't use callbacks
                if (cmd.UserCallback)
                    continue;

                int32_t left   = std::max(int32_t(cmd.ClipRect.x), 0);
                int32_t top    = std::max(int32_t(cmd.ClipRect.y), 0);
                int32_t right  = std::min(int32_t(cmd.ClipRect.z), int32_t(imageExtent.width));
                int32_t bottom = std::min(int32_t(cmd.ClipRect.w), int32_t(imageExtent.height));
                if (right <= left || bottom <= top)
                    continue;

                VkRect2D scissor = {{left, top}, {uint32_t(right - left), uint32_t(bottom - top)}};
                pLogicalDevice->vkd.CmdSetScissor(commandBuffer, 0, 1, &scissor);
                pLogicalDevice->vkd.CmdDrawIndexed(commandBuffer, cmd.ElemCount, 1, indexOffset + cmd.IdxOffset, vertexOffset + cmd.VtxOffset, 0);
            }
            vertexOffset += pDrawList->VtxBuffer.Size;
            indexOffset += pDrawList->IdxBuffer.Size;
        }
    }
} // namespace vkBasalt
