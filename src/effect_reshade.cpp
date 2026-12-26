#include "effect_reshade.hpp"

#include <cstring>
#include <climits>
#include <cstdlib>

#include <set>
#include <variant>
#include <algorithm>
#include <filesystem>
#include <memory>
#include <stdexcept>

#include "image_view.hpp"
#include "descriptor_set.hpp"
#include "buffer.hpp"
#include "renderpass.hpp"
#include "graphics_pipeline.hpp"
#include "framebuffer.hpp"
#include "shader.hpp"
#include "sampler.hpp"
#include "image.hpp"
#include "format.hpp"

#include "util.hpp"

#include "stb_image.h"
#include "stb_image_dds.h"
#include "stb_image_resize.h"

namespace vkBasalt
{
    namespace
    {
        // The functions that create something only log an error and return null handles if it fails
        template<typename T>
        void checkHandle(T handle, const std::string& description)
        {
            if (handle == VK_NULL_HANDLE)
                throw std::runtime_error("the graphics driver can't create " + description);
        }

        template<typename T>
        void checkHandles(const std::vector<T>& handles, const std::string& description)
        {
            for (T handle : handles)
            {
                checkHandle(handle, description);
            }
        }

        // The messages look like "/path/Shader.fx(12, 3): error X3000: syntax error", the ones of the preprocessor contain "preprocessor error"
        // Returns an empty string if there are only warnings
        std::string getFirstError(const std::string& messages, const std::string& shaderFile)
        {
            std::istringstream stream(messages);
            for (std::string line; std::getline(stream, line);)
            {
                for (const std::string type : {"): error", "): preprocessor error"})
                {
                    size_t end   = line.find(type);
                    size_t begin = end != std::string::npos ? line.rfind('(', end) : end;
                    if (begin == std::string::npos)
                        continue;

                    std::string file       = line.substr(0, begin);
                    std::string lineNumber = line.substr(begin + 1, line.find(',', begin) - begin - 1);
                    std::string message    = "line " + lineNumber + ": " + line.substr(end + 3);
                    return file == shaderFile ? message : std::filesystem::path(file).filename().string() + " " + message;
                }
            }
            return "";
        }

        bool isBackBufferOrDepth(const reshadefx::texture_info& texture)
        {
            return texture.semantic == "COLOR" || texture.semantic == "DEPTH";
        }

        // the name of the image file of a texture or nullptr if it has none
        const std::string* getTextureSource(const reshadefx::texture_info& texture)
        {
            auto source = std::find_if(texture.annotations.begin(), texture.annotations.end(), [](const auto& a) { return a.name == "source"; });
            return source != texture.annotations.end() ? &source->value.string_data : nullptr;
        }
    } // namespace

    ReshadeEffect::ReshadeEffect(LogicalDevice*       pLogicalDevice,
                                 VkFormat             format,
                                 VkExtent2D           imageExtent,
                                 std::vector<VkImage> inputImages,
                                 std::vector<VkImage> outputImages,
                                 Config*              pConfig,
                                 std::string          effectName,
                                 std::string          shaderFile)
    {
        Logger::debug("in creating ReshadeEffect");

        this->pLogicalDevice   = pLogicalDevice;
        this->imageExtent      = imageExtent;
        this->inputImages      = inputImages;
        this->outputImages     = outputImages;
        this->pConfig          = pConfig;
        this->effectName       = effectName;
        inputOutputFormatUNORM = convertToUNORM(format);
        inputOutputFormatSRGB  = convertToSRGB(format);

        // most problems are found here, before anything is created
        loadShader(shaderFile);

        // the destructor isn't called if the constructor fails
        try
        {
            createResources(format);
        }
        catch (...)
        {
            destroy();
            throw;
        }
        Logger::debug("finished creating Reshade effect");
    }

    void ReshadeEffect::checkShader(LogicalDevice* pLogicalDevice, VkFormat format, VkExtent2D imageExtent, Config* pConfig, std::string shaderFile)
    {
        ReshadeEffect effect;
        effect.pLogicalDevice         = pLogicalDevice;
        effect.imageExtent            = imageExtent;
        effect.pConfig                = pConfig;
        effect.inputOutputFormatUNORM = convertToUNORM(format);
        effect.inputOutputFormatSRGB  = convertToSRGB(format);
        effect.loadShader(shaderFile);
    }

    void ReshadeEffect::loadShader(const std::string& shaderFile)
    {
        createReshadeModule(shaderFile);
        checkTechnique();
        checkTextures();
    }

    void ReshadeEffect::createResources(VkFormat format)
    {
        inputImageViewsSRGB  = createImageViews(pLogicalDevice, inputOutputFormatSRGB, inputImages);
        inputImageViewsUNORM = createImageViews(pLogicalDevice, inputOutputFormatUNORM, inputImages);
        Logger::debug("created input ImageViews");
        outputImageViewsSRGB  = createImageViews(pLogicalDevice, inputOutputFormatSRGB, outputImages);
        outputImageViewsUNORM = createImageViews(pLogicalDevice, inputOutputFormatUNORM, outputImages);
        Logger::debug("created ImageViews");
        for (auto& imageViews : {inputImageViewsSRGB, inputImageViewsUNORM, outputImageViewsSRGB, outputImageViewsUNORM})
        {
            checkHandles(imageViews, "the image views");
        }

        VkShaderModuleCreateInfo shaderCreateInfo;
        shaderCreateInfo.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        shaderCreateInfo.pNext    = nullptr;
        shaderCreateInfo.flags    = 0;
        shaderCreateInfo.codeSize = module.spirv.size() * sizeof(uint32_t);
        shaderCreateInfo.pCode    = module.spirv.data();

        VkResult result = pLogicalDevice->vkd.CreateShaderModule(pLogicalDevice->device, &shaderCreateInfo, nullptr, &shaderModule);
        ASSERT_VULKAN(result);
        if (result != VK_SUCCESS)
            shaderModule = VK_NULL_HANDLE;
        checkHandle(shaderModule, "the shader module");
        Logger::debug("created reshade shaderModule");

        enumerateReshadeUniforms(module);

        uniforms = createReshadeUniforms(module);

        bufferSize = module.total_uniform_size;
        if (bufferSize)
        {
            if (!createBuffer(pLogicalDevice,
                              bufferSize,
                              VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                              stagingBuffer,
                              stagingBufferMemory))
                throw std::runtime_error("the graphics driver can't create the buffer for the uniforms");

            // Uniforms without a known source are never written
            void* data;
            result = pLogicalDevice->vkd.MapMemory(pLogicalDevice->device, stagingBufferMemory, 0, bufferSize, 0, &data);
            ASSERT_VULKAN(result);
            if (result != VK_SUCCESS)
                throw std::runtime_error("the graphics driver can't map the buffer for the uniforms");
            std::memset(data, 0, bufferSize);
            pLogicalDevice->vkd.UnmapMemory(pLogicalDevice->device, stagingBufferMemory);
        }

        stencilFormat = getStencilFormat(pLogicalDevice);
        Logger::debug("Stencil Format: " + std::to_string(stencilFormat));
        if (stencilFormat == VK_FORMAT_UNDEFINED)
            throw std::runtime_error("the graphics driver has no supported stencil format");
        textureMemory.push_back(VK_NULL_HANDLE);
        stencilImage = createImages(pLogicalDevice,
                                    1,
                                    {imageExtent.width, imageExtent.height, 1},
                                    stencilFormat,
                                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                    textureMemory.back())[0];
        checkHandle(stencilImage, "the stencil image");

        stencilImageView = createImageViews(
            pLogicalDevice, stencilFormat, {stencilImage}, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)[0];
        checkHandle(stencilImageView, "the stencil image view");

        std::vector<std::vector<VkImageView>> imageViewVector;

        for (const auto& texture : module.textures)
        {
            const std::string& name = texture.unique_name;

            textureMipLevels[name] = texture.levels;
            textureExtents[name]   = {texture.width, texture.height, 1};
            // TODO use the depth image from the beginning
            if (isBackBufferOrDepth(texture))
            {
                textureImageViewsUNORM[name] = inputImageViewsUNORM;
                renderImageViewsUNORM[name]  = inputImageViewsUNORM;

                textureImageViewsSRGB[name] = inputImageViewsSRGB;
                renderImageViewsSRGB[name]  = inputImageViewsSRGB;

                textureFormatsUNORM[name] = inputOutputFormatUNORM;
                textureFormatsSRGB[name]  = inputOutputFormatSRGB;
                continue;
            }

            bool     hasSource   = getTextureSource(texture);
            VkFormat imageFormat = convertReshadeFormat(texture.format);

            textureFormatsUNORM[name] = convertToUNORM(imageFormat);
            textureFormatsSRGB[name]  = convertToSRGB(imageFormat);

            // TODO handle mip map levels correctly
            // TODO handle pooled textures better
            VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            if (!hasSource)
                usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

            textureMemory.push_back(VK_NULL_HANDLE);
            std::vector<VkImage> images = createImages(pLogicalDevice,
                                                       1,
                                                       textureExtents[name],
                                                       imageFormat, // TODO search for format and save it
                                                       usage,
                                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                       textureMemory.back(),
                                                       texture.levels);

            textureImages[name] = images;
            checkHandles(images, "the texture " + name.substr(3) + " with " + std::to_string(texture.width) + "x" + std::to_string(texture.height));

            // every swapchain image uses the same texture
            auto createTextureViews = [&](VkFormat viewFormat, uint32_t mipLevels) {
                VkImageView imageView =
                    createImageViews(pLogicalDevice, viewFormat, images, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels)[0];
                checkHandle(imageView, "the image view of the texture " + name.substr(3));
                return std::vector<VkImageView>(inputImages.size(), imageView);
            };
            textureImageViewsUNORM[name] = createTextureViews(textureFormatsUNORM[name], texture.levels);
            textureImageViewsSRGB[name]  = createTextureViews(textureFormatsSRGB[name], texture.levels);

            if (hasSource)
            {
                const std::vector<unsigned char>& pixels = texturePixels[name];
                if (!uploadToImage(pLogicalDevice, images[0], textureExtents[name], pixels.size(), pixels.data(), texture.levels))
                    throw std::runtime_error("there is not enough graphics memory for the texture " + *getTextureSource(texture));
                texturePixels.erase(name);
                continue;
            }

            if (texture.levels > 1)
            {
                renderImageViewsUNORM[name] = createTextureViews(textureFormatsUNORM[name], 1);
                renderImageViewsSRGB[name]  = createTextureViews(textureFormatsSRGB[name], 1);
            }
            else
            {
                renderImageViewsUNORM[name] = textureImageViewsUNORM[name];
                renderImageViewsSRGB[name]  = textureImageViewsSRGB[name];
            }
            // some shaders read the last frame from it, garbage could stay visible forever
            clearImages(pLogicalDevice, images, texture.levels);
        }

        for (size_t i = 0; i < module.samplers.size(); i++)
        {
            reshadefx::sampler_info info = module.samplers[i];

            VkSampler sampler = createReshadeSampler(pLogicalDevice, info);

            samplers.push_back(sampler);
            checkHandle(sampler, "the sampler " + info.unique_name.substr(3));

            imageViewVector.push_back(info.srgb ? textureImageViewsSRGB[info.texture_name] : textureImageViewsUNORM[info.texture_name]);
        }

        imageSamplerDescriptorSetLayout = createImageSamplerDescriptorSetLayout(pLogicalDevice, module.samplers.size());
        uniformDescriptorSetLayout      = createUniformBufferDescriptorSetLayout(pLogicalDevice);
        checkHandle(imageSamplerDescriptorSetLayout, "the descriptor set layout for the samplers");
        checkHandle(uniformDescriptorSetLayout, "the descriptor set layout for the uniforms");
        Logger::debug("created descriptorSetLayouts");

        VkDescriptorPoolSize imagePoolSize;
        imagePoolSize.type            = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        imagePoolSize.descriptorCount = inputImages.size() * module.samplers.size() * 3;

        VkDescriptorPoolSize bufferPoolSize;
        bufferPoolSize.type            = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        bufferPoolSize.descriptorCount = 3;

        std::vector<VkDescriptorPoolSize> poolSizes = {bufferPoolSize};
        if (imagePoolSize.descriptorCount)
            poolSizes.push_back(imagePoolSize);

        descriptorPool = createDescriptorPool(pLogicalDevice, poolSizes);
        checkHandle(descriptorPool, "the descriptor pool");
        Logger::debug("created descriptorPool");

        std::vector<VkDescriptorSetLayout> descriptorSetLayouts = {uniformDescriptorSetLayout, imageSamplerDescriptorSetLayout};

        pipelineLayout = createGraphicsPipelineLayout(pLogicalDevice, descriptorSetLayouts);
        checkHandle(pipelineLayout, "the pipeline layout");

        Logger::debug("created Pipeline layout");

        Logger::debug("output writes: " + std::to_string(outputWrites));
        if (bufferSize)
        {
            bufferDescriptorSet = writeBufferDescriptorSet(pLogicalDevice, descriptorPool, uniformDescriptorSetLayout, stagingBuffer);
            checkHandle(bufferDescriptorSet, "the descriptor set for the uniforms");
        }

        // a shader that only draws a pattern has no samplers
        auto createSamplerDescriptorSets = [&]() {
            std::vector<VkDescriptorSet> descriptorSets;
            if (!samplers.empty())
            {
                descriptorSets = allocateAndWriteImageSamplerDescriptorSets(
                    pLogicalDevice, descriptorPool, imageSamplerDescriptorSetLayout, samplers, imageViewVector);
            }
            checkHandles(descriptorSets, "the descriptor sets for the samplers");
            return descriptorSets;
        };

        inputDescriptorSets = createSamplerDescriptorSets();

        // count the back buffer writes
        for (auto& pass : module.techniques[0].passes)
        {
            if (pass.render_target_names[0] == "")
            {
                outputWrites++;
            }
        }

        // if there is only one outputWrite, we can directly write to outputImages
        if (outputWrites > 1)
        {
            textureMemory.push_back(VK_NULL_HANDLE);
            backBufferImages = createImages(pLogicalDevice,
                                            inputImages.size(),
                                            {imageExtent.width, imageExtent.height, 1},
                                            format, // TODO search for format and save it
                                            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                                            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                            textureMemory.back());

            checkHandles(backBufferImages, "the back buffer images");

            backBufferImageViewsSRGB  = createImageViews(pLogicalDevice, inputOutputFormatSRGB, backBufferImages);
            backBufferImageViewsUNORM = createImageViews(pLogicalDevice, inputOutputFormatUNORM, backBufferImages);
            checkHandles(backBufferImageViewsSRGB, "the back buffer image views");
            checkHandles(backBufferImageViewsUNORM, "the back buffer image views");

            std::replace(imageViewVector.begin(), imageViewVector.end(), inputImageViewsSRGB, backBufferImageViewsSRGB);
            std::replace(imageViewVector.begin(), imageViewVector.end(), inputImageViewsUNORM, backBufferImageViewsUNORM);

            backBufferDescriptorSets = createSamplerDescriptorSets();
        }
        if (outputWrites > 2)
        {
            std::replace(imageViewVector.begin(), imageViewVector.end(), backBufferImageViewsSRGB, outputImageViewsSRGB);
            std::replace(imageViewVector.begin(), imageViewVector.end(), backBufferImageViewsUNORM, outputImageViewsUNORM);
            outputDescriptorSets = createSamplerDescriptorSets();
        }

        Logger::debug("after writing ImageSamplerDescriptorSets");

        bool firstTimeStencilAccess = true; // Used to clear the sttencil attachment on the first time

        for (bool outputToBackBuffer = outputWrites % 2 == 0; auto& pass : module.techniques[0].passes)
        {
            std::vector<VkAttachmentReference>               attachmentReferences;
            std::vector<VkAttachmentDescription>             attachmentDescriptions;
            std::vector<VkPipelineColorBlendAttachmentState> attachmentBlendStates;
            std::vector<std::vector<VkImageView>>            attachmentImageViews;
            std::vector<std::string>                         currentRenderTargets;

            for (int i = 0; i < 8; i++)
            {
                std::string target = pass.render_target_names[i];
                Logger::debug("render target:" + target);

                VkAttachmentDescription attachmentDescription;
                attachmentDescription.flags   = 0;
                attachmentDescription.format  = pass.srgb_write_enable ? textureFormatsSRGB[target] : textureFormatsUNORM[target];
                attachmentDescription.samples = VK_SAMPLE_COUNT_1_BIT;
                attachmentDescription.loadOp  = pass.clear_render_targets ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                : pass.blend_enable       ? VK_ATTACHMENT_LOAD_OP_LOAD
                                                                          : VK_ATTACHMENT_LOAD_OP_DONT_CARE;

                attachmentDescription.storeOp        = VK_ATTACHMENT_STORE_OP_STORE;
                attachmentDescription.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                attachmentDescription.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                attachmentDescription.initialLayout  = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                attachmentDescription.finalLayout    = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

                if (target == "" && i == 0)
                {
                    attachmentDescription.format        = pass.srgb_write_enable ? inputOutputFormatSRGB : inputOutputFormatUNORM;
                    attachmentDescription.loadOp        = VK_ATTACHMENT_LOAD_OP_LOAD;
                    attachmentDescription.storeOp       = VK_ATTACHMENT_STORE_OP_STORE;
                    attachmentDescription.initialLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    attachmentDescription.finalLayout   = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                }
                else if (target == "")
                {
                    break;
                }

                attachmentDescriptions.push_back(attachmentDescription);

                VkAttachmentReference attachmentReference;
                attachmentReference.attachment = i;
                attachmentReference.layout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

                attachmentReferences.push_back(attachmentReference);

                VkPipelineColorBlendAttachmentState colorBlendAttachment;
                colorBlendAttachment.blendEnable         = pass.blend_enable;
                colorBlendAttachment.srcColorBlendFactor = convertReshadeBlendFactor(pass.src_blend);
                colorBlendAttachment.dstColorBlendFactor = convertReshadeBlendFactor(pass.dest_blend);
                colorBlendAttachment.colorBlendOp        = convertReshadeBlendOp(pass.blend_op);
                colorBlendAttachment.srcAlphaBlendFactor = convertReshadeBlendFactor(pass.src_blend_alpha);
                colorBlendAttachment.dstAlphaBlendFactor = convertReshadeBlendFactor(pass.dest_blend_alpha);
                colorBlendAttachment.alphaBlendOp        = convertReshadeBlendOp(pass.blend_op_alpha);
                colorBlendAttachment.colorWriteMask      = pass.color_write_mask & 0xF; // the shader can set more bits

                attachmentBlendStates.push_back(colorBlendAttachment);

                attachmentImageViews.push_back(pass.srgb_write_enable ? renderImageViewsSRGB[target] : renderImageViewsUNORM[target]);
                if (target != "")
                {
                    currentRenderTargets.push_back(target);
                }
            }

            renderTargets.push_back(currentRenderTargets);

            VkRect2D scissor;
            scissor.offset        = {0, 0};
            scissor.extent.width  = pass.viewport_width ? pass.viewport_width : imageExtent.width;
            scissor.extent.height = pass.viewport_height ? pass.viewport_height : imageExtent.height;

            Logger::debug(std::to_string(scissor.extent.width) + " x " + std::to_string(scissor.extent.height));

            uint32_t depthAttachmentCount = 0;

            if (scissor.extent.width == imageExtent.width && scissor.extent.height == imageExtent.height)
            {
                depthAttachmentCount = 1;

                attachmentImageViews.push_back(std::vector<VkImageView>(inputImages.size(), stencilImageView));

                VkAttachmentReference attachmentReference;
                attachmentReference.attachment = attachmentReferences.size();
                attachmentReference.layout     = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

                attachmentReferences.push_back(attachmentReference);

                VkAttachmentDescription attachmentDescription;
                attachmentDescription.flags          = 0;
                attachmentDescription.format         = stencilFormat;
                attachmentDescription.samples        = VK_SAMPLE_COUNT_1_BIT;
                attachmentDescription.loadOp         = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
                attachmentDescription.storeOp        = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                attachmentDescription.stencilLoadOp  = firstTimeStencilAccess ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
                attachmentDescription.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
                attachmentDescription.initialLayout  = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                attachmentDescription.finalLayout    = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

                firstTimeStencilAccess = false;

                attachmentDescriptions.push_back(attachmentDescription);
            }

            // renderpass

            VkSubpassDescription subpassDescription;
            subpassDescription.flags                   = 0;
            subpassDescription.pipelineBindPoint       = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpassDescription.inputAttachmentCount    = 0;
            subpassDescription.pInputAttachments       = nullptr;
            subpassDescription.colorAttachmentCount    = attachmentReferences.size() - depthAttachmentCount;
            subpassDescription.pColorAttachments       = attachmentReferences.data();
            subpassDescription.pResolveAttachments     = nullptr;
            subpassDescription.pDepthStencilAttachment = depthAttachmentCount ? &attachmentReferences.back() : nullptr;
            subpassDescription.preserveAttachmentCount = 0;
            subpassDescription.pPreserveAttachments    = nullptr;

            VkSubpassDependency subpassDependency;
            subpassDependency.srcSubpass      = VK_SUBPASS_EXTERNAL;
            subpassDependency.dstSubpass      = 0;
            subpassDependency.srcStageMask    = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            subpassDependency.dstStageMask    = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            subpassDependency.srcAccessMask   = 0;
            subpassDependency.dstAccessMask   = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            subpassDependency.dependencyFlags = 0;

            VkRenderPassCreateInfo renderPassCreateInfo;
            renderPassCreateInfo.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            renderPassCreateInfo.pNext           = nullptr;
            renderPassCreateInfo.flags           = 0;
            renderPassCreateInfo.attachmentCount = attachmentDescriptions.size();
            renderPassCreateInfo.pAttachments    = attachmentDescriptions.data();
            renderPassCreateInfo.subpassCount    = 1;
            renderPassCreateInfo.pSubpasses      = &subpassDescription;
            renderPassCreateInfo.dependencyCount = 1;
            renderPassCreateInfo.pDependencies   = &subpassDependency;

            VkRenderPass renderPass = VK_NULL_HANDLE;
            result                  = pLogicalDevice->vkd.CreateRenderPass(pLogicalDevice->device, &renderPassCreateInfo, nullptr, &renderPass);
            ASSERT_VULKAN(result);
            checkHandle(renderPass, "a render pass");
            renderPasses.push_back(renderPass);

            static const VkClearValue clearValues[9] = {}; // still needed at apply time

            VkRenderPassBeginInfo renderPassBeginInfo;
            renderPassBeginInfo.sType           = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            renderPassBeginInfo.pNext           = nullptr;
            renderPassBeginInfo.renderPass      = renderPass;
            renderPassBeginInfo.framebuffer     = VK_NULL_HANDLE; // changed at apply time
            renderPassBeginInfo.renderArea      = scissor;
            renderPassBeginInfo.clearValueCount = attachmentDescriptions.size();
            renderPassBeginInfo.pClearValues    = clearValues;

            renderPassBeginInfos.push_back(renderPassBeginInfo);

            // framebuffers

            if (pass.render_target_names[0] == "")
            {
                std::vector<VkImageView> backBufferImageViews = pass.srgb_write_enable ? backBufferImageViewsSRGB : backBufferImageViewsUNORM;
                std::vector<VkImageView> outputImageViews     = pass.srgb_write_enable ? outputImageViewsSRGB : outputImageViewsUNORM;
                framebuffers.push_back(createFramebuffers(
                    pLogicalDevice,
                    renderPass,
                    imageExtent,
                    {outputToBackBuffer ? backBufferImageViews : outputImageViews, std::vector<VkImageView>(inputImages.size(), stencilImageView)}));
                outputToBackBuffer = !outputToBackBuffer;
                switchSamplers.push_back(true);
            }
            else
            {
                framebuffers.push_back(createFramebuffers(pLogicalDevice, renderPass, scissor.extent, attachmentImageViews));
                switchSamplers.push_back(false);
            }
            checkHandles(framebuffers.back(), "the framebuffers");

            blendStates.push_back(attachmentBlendStates);
        }

        graphicsPipelines = createPipelines();
    }

    std::vector<VkPipeline> ReshadeEffect::createPipelines()
    {
        std::vector<VkPipeline> pipelines;

        for (size_t i = 0; i < module.techniques[0].passes.size(); i++)
        {
            auto& pass = module.techniques[0].passes[i];

            VkRect2D scissor = renderPassBeginInfos[i].renderArea;

            VkViewport viewport;
            viewport.x        = 0.0f;
            viewport.y        = 0.0f;
            viewport.width    = static_cast<float>(scissor.extent.width);
            viewport.height   = static_cast<float>(scissor.extent.height);
            viewport.minDepth = 0.0f;
            viewport.maxDepth = 1.0f;

            // Configure effect
            std::vector<VkSpecializationMapEntry> specMapEntrys;
            std::vector<char>                     specData;

            for (uint32_t specId = 0, offset = 0; auto &opt : module.spec_constants)
            {
                if (!opt.name.empty())
                {
                    std::string val = pConfig->getOption<std::string>(opt.name);
                    if (!val.empty())
                    {
                        std::variant<int32_t, uint32_t, float> convertedValue;
                        offset = static_cast<uint32_t>(specData.size());
                        switch (opt.type.base)
                        {
                            case reshadefx::type::t_bool:
                                convertedValue = (int32_t) pConfig->getOption<bool>(opt.name, opt.initializer_value.as_uint[0]);
                                specData.resize(offset + sizeof(VkBool32));
                                std::memcpy(specData.data() + offset, &convertedValue, sizeof(VkBool32));
                                specMapEntrys.push_back({specId, offset, sizeof(VkBool32)});
                                break;
                            case reshadefx::type::t_int:
                                convertedValue = pConfig->getOption<int32_t>(opt.name, opt.initializer_value.as_int[0]);
                                specData.resize(offset + sizeof(int32_t));
                                std::memcpy(specData.data() + offset, &convertedValue, sizeof(int32_t));
                                specMapEntrys.push_back({specId, offset, sizeof(int32_t)});
                                break;
                            case reshadefx::type::t_uint:
                                convertedValue = (uint32_t) pConfig->getOption<int32_t>(opt.name, opt.initializer_value.as_int[0]);
                                specData.resize(offset + sizeof(uint32_t));
                                std::memcpy(specData.data() + offset, &convertedValue, sizeof(uint32_t));
                                specMapEntrys.push_back({specId, offset, sizeof(uint32_t)});
                                break;
                            case reshadefx::type::t_float:
                                convertedValue = pConfig->getOption<float>(opt.name, opt.initializer_value.as_float[0]);
                                specData.resize(offset + sizeof(float));
                                std::memcpy(specData.data() + offset, &convertedValue, sizeof(float));
                                specMapEntrys.push_back({specId, offset, sizeof(float)});
                                break;
                            default:
                                // do nothing
                                break;
                        }
                    }
                }
                specId++;
            }

            VkSpecializationInfo specializationInfo;
            if (specMapEntrys.size() > 0)
            {
                specializationInfo = {.mapEntryCount = static_cast<uint32_t>(specMapEntrys.size()),
                                      .pMapEntries   = specMapEntrys.data(),
                                      .dataSize      = specData.size(),
                                      .pData         = specData.data()};
            }

            VkPipelineShaderStageCreateInfo shaderStageCreateInfoVert;
            shaderStageCreateInfoVert.sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            shaderStageCreateInfoVert.pNext               = nullptr;
            shaderStageCreateInfoVert.flags               = 0;
            shaderStageCreateInfoVert.stage               = VK_SHADER_STAGE_VERTEX_BIT;
            shaderStageCreateInfoVert.module              = shaderModule;
            shaderStageCreateInfoVert.pName               = pass.vs_entry_point.c_str();
            shaderStageCreateInfoVert.pSpecializationInfo = (specMapEntrys.size() > 0) ? &specializationInfo : nullptr;

            VkPipelineShaderStageCreateInfo shaderStageCreateInfoFrag;
            shaderStageCreateInfoFrag.sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            shaderStageCreateInfoFrag.pNext               = nullptr;
            shaderStageCreateInfoFrag.flags               = 0;
            shaderStageCreateInfoFrag.stage               = VK_SHADER_STAGE_FRAGMENT_BIT;
            shaderStageCreateInfoFrag.module              = shaderModule;
            shaderStageCreateInfoFrag.pName               = pass.ps_entry_point.c_str();
            shaderStageCreateInfoFrag.pSpecializationInfo = (specMapEntrys.size() > 0) ? &specializationInfo : nullptr;

            VkPipelineShaderStageCreateInfo shaderStages[] = {shaderStageCreateInfoVert, shaderStageCreateInfoFrag};

            VkPipelineVertexInputStateCreateInfo vertexInputCreateInfo;
            vertexInputCreateInfo.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
            vertexInputCreateInfo.pNext                           = nullptr;
            vertexInputCreateInfo.flags                           = 0;
            vertexInputCreateInfo.vertexBindingDescriptionCount   = 0;
            vertexInputCreateInfo.pVertexBindingDescriptions      = nullptr;
            vertexInputCreateInfo.vertexAttributeDescriptionCount = 0;
            vertexInputCreateInfo.pVertexAttributeDescriptions    = nullptr;

            VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

            switch (pass.topology)
            {
                case reshadefx::primitive_topology::point_list: topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; break;
                case reshadefx::primitive_topology::line_list: topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; break;
                case reshadefx::primitive_topology::line_strip: topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; break;
                case reshadefx::primitive_topology::triangle_list: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
                case reshadefx::primitive_topology::triangle_strip: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; break;
                default: Logger::err("unsupported primitiv type" + convertToString((uint8_t) pass.topology)); break;
            }

            VkPipelineInputAssemblyStateCreateInfo inputAssemblyCreateInfo;
            inputAssemblyCreateInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
            inputAssemblyCreateInfo.pNext                  = nullptr;
            inputAssemblyCreateInfo.flags                  = 0;
            inputAssemblyCreateInfo.topology               = topology;
            inputAssemblyCreateInfo.primitiveRestartEnable = VK_FALSE;

            VkPipelineViewportStateCreateInfo viewportStateCreateInfo;
            viewportStateCreateInfo.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
            viewportStateCreateInfo.pNext         = nullptr;
            viewportStateCreateInfo.flags         = 0;
            viewportStateCreateInfo.viewportCount = 1;
            viewportStateCreateInfo.pViewports    = &viewport;
            viewportStateCreateInfo.scissorCount  = 1;
            viewportStateCreateInfo.pScissors     = &scissor;

            VkPipelineRasterizationStateCreateInfo rasterizationCreateInfo;
            rasterizationCreateInfo.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
            rasterizationCreateInfo.pNext                   = nullptr;
            rasterizationCreateInfo.flags                   = 0;
            rasterizationCreateInfo.depthClampEnable        = VK_FALSE;
            rasterizationCreateInfo.rasterizerDiscardEnable = VK_FALSE;
            rasterizationCreateInfo.polygonMode             = VK_POLYGON_MODE_FILL;
            rasterizationCreateInfo.cullMode                = VK_CULL_MODE_NONE;
            rasterizationCreateInfo.frontFace               = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rasterizationCreateInfo.depthBiasEnable         = VK_FALSE;
            rasterizationCreateInfo.depthBiasConstantFactor = 0.0f;
            rasterizationCreateInfo.depthBiasClamp          = 0.0f;
            rasterizationCreateInfo.depthBiasSlopeFactor    = 0.0f;
            rasterizationCreateInfo.lineWidth               = 1.0f;

            VkPipelineMultisampleStateCreateInfo multisampleCreateInfo;
            multisampleCreateInfo.sType                 = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
            multisampleCreateInfo.pNext                 = nullptr;
            multisampleCreateInfo.flags                 = 0;
            multisampleCreateInfo.rasterizationSamples  = VK_SAMPLE_COUNT_1_BIT;
            multisampleCreateInfo.sampleShadingEnable   = VK_FALSE;
            multisampleCreateInfo.minSampleShading      = 1.0f;
            multisampleCreateInfo.pSampleMask           = nullptr;
            multisampleCreateInfo.alphaToCoverageEnable = VK_FALSE;
            multisampleCreateInfo.alphaToOneEnable      = VK_FALSE;

            VkPipelineColorBlendStateCreateInfo colorBlendCreateInfo;
            colorBlendCreateInfo.sType             = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
            colorBlendCreateInfo.pNext             = nullptr;
            colorBlendCreateInfo.flags             = 0;
            colorBlendCreateInfo.logicOpEnable     = VK_FALSE;
            colorBlendCreateInfo.logicOp           = VK_LOGIC_OP_NO_OP;
            colorBlendCreateInfo.attachmentCount   = blendStates[i].size();
            colorBlendCreateInfo.pAttachments      = blendStates[i].data();
            colorBlendCreateInfo.blendConstants[0] = 0.0f;
            colorBlendCreateInfo.blendConstants[1] = 0.0f;
            colorBlendCreateInfo.blendConstants[2] = 0.0f;
            colorBlendCreateInfo.blendConstants[3] = 0.0f;

            VkPipelineDynamicStateCreateInfo dynamicStateCreateInfo;
            dynamicStateCreateInfo.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
            dynamicStateCreateInfo.pNext             = nullptr;
            dynamicStateCreateInfo.flags             = 0;
            dynamicStateCreateInfo.dynamicStateCount = 0;
            dynamicStateCreateInfo.pDynamicStates    = nullptr;

            VkPipelineDepthStencilStateCreateInfo depthStencilStateCreateInfo = {};

            depthStencilStateCreateInfo.sType                 = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
            depthStencilStateCreateInfo.pNext                 = nullptr;
            depthStencilStateCreateInfo.depthTestEnable       = VK_FALSE;
            depthStencilStateCreateInfo.depthWriteEnable      = VK_FALSE;
            depthStencilStateCreateInfo.depthCompareOp        = VK_COMPARE_OP_ALWAYS;
            depthStencilStateCreateInfo.depthBoundsTestEnable = VK_FALSE;
            depthStencilStateCreateInfo.stencilTestEnable     = pass.stencil_enable;
            depthStencilStateCreateInfo.front.failOp          = convertReshadeStencilOp(pass.stencil_op_fail);
            depthStencilStateCreateInfo.front.passOp          = convertReshadeStencilOp(pass.stencil_op_pass);
            depthStencilStateCreateInfo.front.depthFailOp     = convertReshadeStencilOp(pass.stencil_op_depth_fail);
            depthStencilStateCreateInfo.front.compareOp       = convertReshadeCompareOp(pass.stencil_comparison_func);
            depthStencilStateCreateInfo.front.compareMask     = pass.stencil_read_mask;
            depthStencilStateCreateInfo.front.writeMask       = pass.stencil_write_mask;
            depthStencilStateCreateInfo.front.reference       = pass.stencil_reference_value;
            depthStencilStateCreateInfo.back                  = depthStencilStateCreateInfo.front;
            depthStencilStateCreateInfo.minDepthBounds        = 0.0f;
            depthStencilStateCreateInfo.maxDepthBounds        = 1.0f;

            VkGraphicsPipelineCreateInfo pipelineCreateInfo;
            pipelineCreateInfo.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
            pipelineCreateInfo.pNext               = nullptr;
            pipelineCreateInfo.flags               = 0;
            pipelineCreateInfo.stageCount          = 2;
            pipelineCreateInfo.pStages             = shaderStages;
            pipelineCreateInfo.pVertexInputState   = &vertexInputCreateInfo;
            pipelineCreateInfo.pInputAssemblyState = &inputAssemblyCreateInfo;
            pipelineCreateInfo.pTessellationState  = nullptr;
            pipelineCreateInfo.pViewportState      = &viewportStateCreateInfo;
            pipelineCreateInfo.pRasterizationState = &rasterizationCreateInfo;
            pipelineCreateInfo.pMultisampleState   = &multisampleCreateInfo;
            pipelineCreateInfo.pDepthStencilState  = &depthStencilStateCreateInfo;
            pipelineCreateInfo.pColorBlendState    = &colorBlendCreateInfo;
            pipelineCreateInfo.pDynamicState       = &dynamicStateCreateInfo;
            pipelineCreateInfo.layout              = pipelineLayout;
            pipelineCreateInfo.renderPass          = renderPasses[i];
            pipelineCreateInfo.subpass             = 0;
            pipelineCreateInfo.basePipelineHandle  = VK_NULL_HANDLE;
            pipelineCreateInfo.basePipelineIndex   = -1;

            VkPipeline pipeline = VK_NULL_HANDLE;
            VkResult   result =
                pLogicalDevice->vkd.CreateGraphicsPipelines(pLogicalDevice->device, VK_NULL_HANDLE, 1, &pipelineCreateInfo, nullptr, &pipeline);
            ASSERT_VULKAN(result);
            if (result != VK_SUCCESS)
            {
                pipelines.push_back(pipeline);
                destroyPipelines(pipelines);
                throw std::runtime_error("the graphics driver can't create the pipeline for " + pass.ps_entry_point);
            }

            pipelines.push_back(pipeline);

            Logger::debug("vertex   entry: " + pass.vs_entry_point);
            Logger::debug("fragment entry: " + pass.ps_entry_point);
        }
        return pipelines;
    }

    bool ReshadeEffect::reloadOptions()
    {
        // The options are only used in the pipelines. Without compiling the shader again it doesn't matter if the file changed in the meantime.
        std::vector<VkPipeline> pipelines;
        try
        {
            pipelines = createPipelines();
        }
        catch (const std::exception& e)
        {
            Logger::err("failed to apply the changed options of " + effectName + ": " + e.what());
            return true;
        }
        std::swap(pipelines, graphicsPipelines);
        destroyPipelines(pipelines);
        return true;
    }

    void ReshadeEffect::destroyPipelines(const std::vector<VkPipeline>& pipelines)
    {
        for (VkPipeline pipeline : pipelines)
        {
            pLogicalDevice->vkd.DestroyPipeline(pLogicalDevice->device, pipeline, nullptr);
        }
    }

    std::vector<EffectSetting> ReshadeEffect::getSettings(const std::vector<std::string>& pathOptions) const
    {
        return getReshadeSettings(module.spec_constants, pathOptions);
    }

    void ReshadeEffect::updateEffect()
    {
        if (bufferSize)
        {
            void*    data;
            VkResult result = pLogicalDevice->vkd.MapMemory(pLogicalDevice->device, stagingBufferMemory, 0, bufferSize, 0, &data);
            ASSERT_VULKAN(result);
            if (result != VK_SUCCESS)
                return;
            for (auto& uniform : uniforms)
            {
                uniform->update(data);
            }
            pLogicalDevice->vkd.UnmapMemory(pLogicalDevice->device, stagingBufferMemory);
        }
    }

    void ReshadeEffect::useDepthImage(VkImageView depthImageView)
    {
        std::vector<std::string> depthTextureNames;

        for (auto& texture : module.textures)
        {
            if (texture.semantic == "DEPTH")
            {
                depthTextureNames.push_back(texture.unique_name);
            }
        }

        for (size_t i = 0; i < module.samplers.size(); i++)
        {
            reshadefx::sampler_info info = module.samplers[i];
            for (auto& name : depthTextureNames)
            {
                if (info.texture_name == name)
                {
                    for (uint32_t j = 0; j < inputImages.size(); j++)
                    {
                        VkDescriptorImageInfo imageInfo;
                        imageInfo.sampler = samplers[i];
                        // Use a input image if there is no depth image to prevent a crash
                        imageInfo.imageView   = depthImageView ? depthImageView : inputImageViewsUNORM[j];
                        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

                        VkWriteDescriptorSet writeDescriptorSet = {};

                        writeDescriptorSet.sType            = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                        writeDescriptorSet.pNext            = nullptr;
                        writeDescriptorSet.dstSet           = inputDescriptorSets[j];
                        writeDescriptorSet.dstBinding       = i;
                        writeDescriptorSet.dstArrayElement  = 0;
                        writeDescriptorSet.descriptorCount  = 1;
                        writeDescriptorSet.descriptorType   = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                        writeDescriptorSet.pImageInfo       = &imageInfo;
                        writeDescriptorSet.pBufferInfo      = nullptr;
                        writeDescriptorSet.pTexelBufferView = nullptr;

                        pLogicalDevice->vkd.UpdateDescriptorSets(pLogicalDevice->device, 1, &writeDescriptorSet, 0, nullptr);
                        if (outputWrites > 1)
                        {
                            writeDescriptorSet.dstSet = backBufferDescriptorSets[j];
                            pLogicalDevice->vkd.UpdateDescriptorSets(pLogicalDevice->device, 1, &writeDescriptorSet, 0, nullptr);
                        }
                        if (outputWrites > 2)
                        {
                            writeDescriptorSet.dstSet = outputDescriptorSets[j];
                            pLogicalDevice->vkd.UpdateDescriptorSets(pLogicalDevice->device, 1, &writeDescriptorSet, 0, nullptr);
                        }
                    }
                    break;
                }
            }
        }
    }
    void ReshadeEffect::applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer)
    {
        Logger::debug("applying ReshadeEffect to command buffer" + convertToString(commandBuffer));
        // Used to make the Image accessable by the shader
        VkImageMemoryBarrier memoryBarrier;
        memoryBarrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        memoryBarrier.pNext               = nullptr;
        memoryBarrier.srcAccessMask       = VK_ACCESS_MEMORY_WRITE_BIT;
        memoryBarrier.dstAccessMask       = VK_ACCESS_SHADER_READ_BIT;
        memoryBarrier.oldLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        memoryBarrier.newLayout           = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        memoryBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        memoryBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        memoryBarrier.image               = inputImages[imageIndex];

        memoryBarrier.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        memoryBarrier.subresourceRange.baseMipLevel   = 0;
        memoryBarrier.subresourceRange.levelCount     = 1;
        memoryBarrier.subresourceRange.baseArrayLayer = 0;
        memoryBarrier.subresourceRange.layerCount     = 1;

        // Reverses the first Barrier
        VkImageMemoryBarrier secondBarrier;
        secondBarrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        secondBarrier.pNext               = nullptr;
        secondBarrier.srcAccessMask       = VK_ACCESS_SHADER_READ_BIT;
        secondBarrier.dstAccessMask       = 0;
        secondBarrier.oldLayout           = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        secondBarrier.newLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        secondBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        secondBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        secondBarrier.image               = inputImages[imageIndex];

        secondBarrier.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        secondBarrier.subresourceRange.baseMipLevel   = 0;
        secondBarrier.subresourceRange.levelCount     = 1;
        secondBarrier.subresourceRange.baseArrayLayer = 0;
        secondBarrier.subresourceRange.layerCount     = 1;

        pLogicalDevice->vkd.CmdPipelineBarrier(
            commandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &memoryBarrier);
        memoryBarrier.image     = outputImages[imageIndex];
        memoryBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        memoryBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        pLogicalDevice->vkd.CmdPipelineBarrier(
            commandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &memoryBarrier);
        if (outputWrites > 1)
        {
            memoryBarrier.image = backBufferImages[imageIndex];
            pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                                   VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                                   VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                                   0,
                                                   0,
                                                   nullptr,
                                                   0,
                                                   nullptr,
                                                   1,
                                                   &memoryBarrier);
        }

        // stencil image
        memoryBarrier.image                       = stencilImage;
        memoryBarrier.srcAccessMask               = 0;
        memoryBarrier.dstAccessMask               = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        memoryBarrier.oldLayout                   = VK_IMAGE_LAYOUT_UNDEFINED;
        memoryBarrier.newLayout                   = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        memoryBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT | VK_IMAGE_ASPECT_DEPTH_BIT;

        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                               VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               1,
                                               &memoryBarrier);

        Logger::debug("after the first pipeline barrier");

        if (!samplers.empty())
        {
            pLogicalDevice->vkd.CmdBindDescriptorSets(
                commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1, &(inputDescriptorSets[imageIndex]), 0, nullptr);
        }
        Logger::debug("after binding image sampler");

        if (bufferSize)
        {
            pLogicalDevice->vkd.CmdBindDescriptorSets(
                commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &bufferDescriptorSet, 0, nullptr);
            Logger::debug("after binding uniform buffer");
        }

        bool backBufferNext = outputWrites % 2 == 0;
        for (size_t i = 0; i < graphicsPipelines.size(); i++)
        {
            renderPassBeginInfos[i].framebuffer = framebuffers[i][imageIndex];

            Logger::debug("before beginn renderpass");
            pLogicalDevice->vkd.CmdBeginRenderPass(commandBuffer, &renderPassBeginInfos[i], VK_SUBPASS_CONTENTS_INLINE);
            Logger::debug("after beginn renderpass");

            pLogicalDevice->vkd.CmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipelines[i]);
            Logger::debug("after bind pipeliene");

            pLogicalDevice->vkd.CmdDraw(commandBuffer, module.techniques[0].passes[i].num_vertices, 1, 0, 0);
            Logger::debug("after draw");

            pLogicalDevice->vkd.CmdEndRenderPass(commandBuffer);
            Logger::debug("after end renderpass");

            if (switchSamplers[i] && outputWrites > 1 && !samplers.empty())
            {
                if (backBufferNext)
                {
                    pLogicalDevice->vkd.CmdBindDescriptorSets(
                        commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1, &(backBufferDescriptorSets[imageIndex]), 0, nullptr);
                }
                else if (outputWrites > 2)
                {
                    pLogicalDevice->vkd.CmdBindDescriptorSets(
                        commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1, &(outputDescriptorSets[imageIndex]), 0, nullptr);
                }
                backBufferNext = !backBufferNext;
            }

            for (auto& renderTarget : renderTargets[i])
            {
                generateMipMaps(
                    pLogicalDevice, commandBuffer, textureImages[renderTarget][0], textureExtents[renderTarget], textureMipLevels[renderTarget]);
            }
        }
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               1,
                                               &secondBarrier);
        secondBarrier.image = outputImages[imageIndex];
        pLogicalDevice->vkd.CmdPipelineBarrier(commandBuffer,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                               0,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               1,
                                               &secondBarrier);
        Logger::debug("after the second pipeline barrier");
    }

    ReshadeEffect::~ReshadeEffect()
    {
        Logger::debug("destroying ReshadeEffect" + convertToString(this));
        destroy();
    }

    // Also used if only some of the resources were created, the others are null
    void ReshadeEffect::destroy()
    {
        // only checked, there might not even be a device
        if (inputImages.empty())
            return;

        destroyPipelines(graphicsPipelines);

        pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, stagingBufferMemory, nullptr);
        pLogicalDevice->vkd.DestroyBuffer(pLogicalDevice->device, stagingBuffer, nullptr);

        pLogicalDevice->vkd.DestroyPipelineLayout(pLogicalDevice->device, pipelineLayout, nullptr);
        for (auto& renderPass : renderPasses)
        {
            pLogicalDevice->vkd.DestroyRenderPass(pLogicalDevice->device, renderPass, nullptr);
        }

        pLogicalDevice->vkd.DestroyDescriptorSetLayout(pLogicalDevice->device, imageSamplerDescriptorSetLayout, nullptr);
        pLogicalDevice->vkd.DestroyDescriptorSetLayout(pLogicalDevice->device, uniformDescriptorSetLayout, nullptr);

        pLogicalDevice->vkd.DestroyShaderModule(pLogicalDevice->device, shaderModule, nullptr);

        pLogicalDevice->vkd.DestroyDescriptorPool(pLogicalDevice->device, descriptorPool, nullptr);
        for (auto& imageView : outputImageViewsSRGB)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, imageView, nullptr);
        }
        for (auto& imageView : outputImageViewsUNORM)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, imageView, nullptr);
        }

        for (auto& imageView : backBufferImageViewsSRGB)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, imageView, nullptr);
        }
        for (auto& imageView : backBufferImageViewsUNORM)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, imageView, nullptr);
        }

        for (auto& fbs : framebuffers)
        {
            for (auto& fb : fbs)
            {
                pLogicalDevice->vkd.DestroyFramebuffer(pLogicalDevice->device, fb, nullptr);
            }
        }

        // the textures share some of the image views
        std::set<VkImageView> imageViewSet(inputImageViewsSRGB.begin(), inputImageViewsSRGB.end());
        imageViewSet.insert(inputImageViewsUNORM.begin(), inputImageViewsUNORM.end());

        for (auto& it : textureImageViewsSRGB)
        {
            for (auto imageView : it.second)
            {
                imageViewSet.insert(imageView);
            }
        }
        for (auto& it : textureImageViewsUNORM)
        {
            for (auto imageView : it.second)
            {
                imageViewSet.insert(imageView);
            }
        }

        for (auto& it : renderImageViewsSRGB)
        {
            for (auto imageView : it.second)
            {
                imageViewSet.insert(imageView);
            }
        }
        for (auto& it : renderImageViewsUNORM)
        {
            for (auto imageView : it.second)
            {
                imageViewSet.insert(imageView);
            }
        }

        for (auto imageView : imageViewSet)
        {
            pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, imageView, nullptr);
        }
        pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, stencilImageView, nullptr);

        for (auto& it : textureImages)
        {
            for (auto image : it.second)
            {
                pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
            }
        }

        for (auto& image : backBufferImages)
        {
            pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
        }

        pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, stencilImage, nullptr);

        for (auto& sampler : samplers)
        {
            pLogicalDevice->vkd.DestroySampler(pLogicalDevice->device, sampler, nullptr);
        }

        for (auto& memory : textureMemory)
        {
            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, memory, nullptr);
        }
    }

    void ReshadeEffect::createReshadeModule(const std::string& shaderFile)
    {
        if (shaderFile.empty())
            throw std::runtime_error("there is no built-in effect with this name and no shader file is set for it");

        std::error_code error;
        if (!std::filesystem::is_regular_file(shaderFile, error))
            throw std::runtime_error("can't find the shader file " + shaderFile);

        reshadefx::preprocessor preprocessor;
        preprocessor.add_macro_definition("__RESHADE__", std::to_string(INT_MAX));
        preprocessor.add_macro_definition("__RESHADE_PERFORMANCE_MODE__", "1");
        preprocessor.add_macro_definition("__RENDERER__", "0x20000");
        // TODO add more macros

        preprocessor.add_macro_definition("BUFFER_WIDTH", std::to_string(imageExtent.width));
        preprocessor.add_macro_definition("BUFFER_HEIGHT", std::to_string(imageExtent.height));
        preprocessor.add_macro_definition("BUFFER_RCP_WIDTH", "(1.0 / BUFFER_WIDTH)");
        preprocessor.add_macro_definition("BUFFER_RCP_HEIGHT", "(1.0 / BUFFER_HEIGHT)");
        bool is10Bit = inputOutputFormatUNORM == VK_FORMAT_A2R10G10B10_UNORM_PACK32 || inputOutputFormatUNORM == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        preprocessor.add_macro_definition("BUFFER_COLOR_DEPTH", is10Bit ? "10" : "8");
        // the name in newer versions of ReShade
        preprocessor.add_macro_definition("BUFFER_COLOR_BIT_DEPTH", is10Bit ? "10" : "8");
        std::string includePath = pConfig->getOption<std::string>("reshadeIncludePath");
        if (!includePath.empty())
            preprocessor.add_include_path(includePath);

        bool        success = preprocessor.append_file(shaderFile);
        std::string errors  = preprocessor.errors();
        if (errors != "")
            Logger::warn(errors);
        if (!success)
        {
            std::string firstError = getFirstError(errors, shaderFile);
            throw std::runtime_error(firstError.empty() ? "can't read the shader file " + shaderFile : firstError);
        }

        reshadefx::parser parser;

        std::unique_ptr<reshadefx::codegen> codegen(reshadefx::create_codegen_spirv(
            true /* vulkan semantics */, true /* debug info */, true /* uniforms to spec constants */, true /*flip vertex shader*/));
        success = parser.parse(std::move(preprocessor.output()), codegen.get());

        errors = parser.errors();
        if (errors != "")
            Logger::warn(errors);
        // warnings are fine
        std::string firstError = getFirstError(errors, shaderFile);
        if (!success || !firstError.empty())
            throw std::runtime_error(firstError.empty() ? "the shader can't be compiled" : firstError);

        codegen->write_result(module);
        Logger::debug("compiled the shader");
    }

    void ReshadeEffect::checkTechnique()
    {
        // TODO support the other techniques, this only uses the first one
        if (module.techniques.empty())
            throw std::runtime_error("the shader has no technique");

        VkPhysicalDeviceProperties properties;
        pLogicalDevice->vki.GetPhysicalDeviceProperties(pLogicalDevice->physicalDevice, &properties);

        uint32_t samplerLimit = std::min(properties.limits.maxPerStageDescriptorSamplers, properties.limits.maxPerStageDescriptorSampledImages);
        if (module.samplers.size() > samplerLimit)
            throw std::runtime_error("the shader uses " + std::to_string(module.samplers.size()) + " samplers, the graphics driver only supports "
                                     + std::to_string(samplerLimit));

        bool drawsToBackBuffer = false;
        for (auto& pass : module.techniques[0].passes)
        {
            auto   begin = std::begin(pass.render_target_names);
            auto   end   = std::end(pass.render_target_names);
            size_t count = std::find(begin, end, "") - begin;
            if (std::find_if(begin + count, end, [](const auto& name) { return name != ""; }) != end)
                throw std::runtime_error("a pass skips a render target, that is not supported");
            if (count > properties.limits.maxColorAttachments)
                throw std::runtime_error("a pass uses more render targets than the graphics driver supports");

            drawsToBackBuffer |= count == 0;

            for (const auto& texture : module.textures)
            {
                if (std::find(begin, begin + count, texture.unique_name) != begin + count
                    && (isBackBufferOrDepth(texture) || getTextureSource(texture)))
                    throw std::runtime_error("a pass draws to the read-only texture " + texture.unique_name.substr(3));
            }
        }
        if (!drawsToBackBuffer)
            throw std::runtime_error(module.techniques.size() > 1 ? "the shader needs more than one technique, that is not supported"
                                                                  : "the shader doesn't draw to the screen");
    }

    void ReshadeEffect::checkTextures()
    {
        VkPhysicalDeviceProperties properties;
        pLogicalDevice->vki.GetPhysicalDeviceProperties(pLogicalDevice->physicalDevice, &properties);

        for (auto& texture : module.textures)
        {
            if (isBackBufferOrDepth(texture))
                continue;

            std::string        name   = "the texture " + texture.unique_name.substr(3);
            const std::string* source = getTextureSource(texture);

            uint32_t limit = properties.limits.maxImageDimension2D;
            if (texture.width == 0 || texture.height == 0 || texture.width > limit || texture.height > limit)
                throw std::runtime_error(name + " has the unsupported size " + std::to_string(texture.width) + "x" + std::to_string(texture.height));

            uint32_t maxLevels = 1;
            while (std::max(texture.width, texture.height) >> maxLevels)
            {
                maxLevels++;
            }
            texture.levels = std::clamp(texture.levels, 1u, maxLevels);

            VkFormat             format   = convertReshadeFormat(texture.format);
            VkFormatFeatureFlags features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            if (!source)
                features |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
            if (format == VK_FORMAT_UNDEFINED || getSupportedFormat(pLogicalDevice, {format}, features) == VK_FORMAT_UNDEFINED)
                throw std::runtime_error(name + " has an unsupported format");

            if (source)
                texturePixels[texture.unique_name] = loadTexture(*source, texture, format);
        }
    }

    std::vector<unsigned char> ReshadeEffect::loadTexture(const std::string& fileName, const reshadefx::texture_info& texture, VkFormat format)
    {
        int desiredChannels;
        switch (format)
        {
            case VK_FORMAT_R8_UNORM: desiredChannels = STBI_grey; break;
            case VK_FORMAT_R8G8_UNORM:
                desiredChannels = STBI_rgb_alpha; // TODO why doesn't STBI_grey_alpha work?
                break;
            case VK_FORMAT_R8G8B8A8_UNORM: desiredChannels = STBI_rgb_alpha; break;
            default: throw std::runtime_error("the format of the texture " + texture.unique_name.substr(3) + " isn't supported for image files");
        }

        std::string     filePath = pConfig->getOption<std::string>("reshadeTexturePath") + "/" + fileName;
        std::error_code error;
        FILE*           file = std::filesystem::is_regular_file(filePath, error) ? fopen(filePath.c_str(), "rb") : nullptr;
        if (file == nullptr)
        {
            Logger::warn("couldn't open texture: " + filePath);
            throw std::runtime_error("can't find the texture " + fileName);
        }

        int      width    = 0;
        int      height   = 0;
        int      channels = 0;
        stbi_uc* pData    = stbi_dds_test_file(file) ? stbi_dds_load_from_file(file, &width, &height, &channels, desiredChannels)
                                                     : stbi_load_from_file(file, &width, &height, &channels, desiredChannels);
        fclose(file);
        std::unique_ptr<stbi_uc, void (*)(void*)> pixels(pData, stbi_image_free);
        if (!pixels || width <= 0 || height <= 0)
            throw std::runtime_error("the texture " + fileName + " is damaged or has an unsupported type");

        // change RGBA to RG
        if (format == VK_FORMAT_R8G8_UNORM)
        {
            size_t size = size_t(width) * height * 4;
            for (size_t source = 0, target = 0; source < size; source += 4, target += 2)
            {
                pData[target]     = pData[source];
                pData[target + 1] = pData[source + 1];
            }
            desiredChannels = 2;
        }

        size_t size = size_t(texture.width) * texture.height * desiredChannels;
        if (size > INT_MAX)
            throw std::runtime_error("the texture " + texture.unique_name.substr(3) + " is too big");

        if (static_cast<uint32_t>(width) == texture.width && static_cast<uint32_t>(height) == texture.height)
            return std::vector<unsigned char>(pData, pData + size);

        std::vector<unsigned char> resizedPixels(size);
        if (!stbir_resize_uint8(pData, width, height, 0, resizedPixels.data(), texture.width, texture.height, 0, desiredChannels))
            throw std::runtime_error("can't resize the texture " + fileName);
        return resizedPixels;
    }

    VkFormat ReshadeEffect::convertReshadeFormat(reshadefx::texture_format texFormat)
    {
        switch (texFormat)
        {
            case reshadefx::texture_format::r8: return VK_FORMAT_R8_UNORM;
            case reshadefx::texture_format::r16f: return VK_FORMAT_R16_SFLOAT;
            case reshadefx::texture_format::r32f: return VK_FORMAT_R32_SFLOAT;
            case reshadefx::texture_format::rg8: return VK_FORMAT_R8G8_UNORM;
            case reshadefx::texture_format::rg16: return VK_FORMAT_R16G16_UNORM;
            case reshadefx::texture_format::rg16f: return VK_FORMAT_R16G16_SFLOAT;
            case reshadefx::texture_format::rg32f: return VK_FORMAT_R32G32_SFLOAT;
            case reshadefx::texture_format::rgba8: return VK_FORMAT_R8G8B8A8_UNORM;
            case reshadefx::texture_format::rgba16: return VK_FORMAT_R16G16B16A16_UNORM;
            case reshadefx::texture_format::rgba16f: return VK_FORMAT_R16G16B16A16_SFLOAT;
            case reshadefx::texture_format::rgba32f: return VK_FORMAT_R32G32B32A32_SFLOAT;
            case reshadefx::texture_format::rgb10a2: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
            default: return VK_FORMAT_UNDEFINED;
        }
    }

    VkCompareOp ReshadeEffect::convertReshadeCompareOp(reshadefx::pass_stencil_func compareOp)
    {
        switch (compareOp)
        {
            case reshadefx::pass_stencil_func::never: return VK_COMPARE_OP_NEVER;
            case reshadefx::pass_stencil_func::less: return VK_COMPARE_OP_LESS;
            case reshadefx::pass_stencil_func::equal: return VK_COMPARE_OP_EQUAL;
            case reshadefx::pass_stencil_func::less_equal: return VK_COMPARE_OP_LESS_OR_EQUAL;
            case reshadefx::pass_stencil_func::greater: return VK_COMPARE_OP_GREATER;
            case reshadefx::pass_stencil_func::not_equal: return VK_COMPARE_OP_NOT_EQUAL;
            case reshadefx::pass_stencil_func::greater_equal: return VK_COMPARE_OP_GREATER_OR_EQUAL;
            case reshadefx::pass_stencil_func::always: return VK_COMPARE_OP_ALWAYS;
            default: return VK_COMPARE_OP_ALWAYS;
        }
    }

    VkStencilOp ReshadeEffect::convertReshadeStencilOp(reshadefx::pass_stencil_op stencilOp)
    {
        switch (stencilOp)
        {
            case reshadefx::pass_stencil_op::zero: return VK_STENCIL_OP_ZERO;
            case reshadefx::pass_stencil_op::keep: return VK_STENCIL_OP_KEEP;
            case reshadefx::pass_stencil_op::replace: return VK_STENCIL_OP_REPLACE;
            case reshadefx::pass_stencil_op::incr_sat: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
            case reshadefx::pass_stencil_op::decr_sat: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
            case reshadefx::pass_stencil_op::invert: return VK_STENCIL_OP_INVERT;
            case reshadefx::pass_stencil_op::incr: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
            case reshadefx::pass_stencil_op::decr: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
            default: return VK_STENCIL_OP_KEEP;
        }
    }

    VkBlendOp ReshadeEffect::convertReshadeBlendOp(reshadefx::pass_blend_op blendOp)
    {
        switch (blendOp)
        {
            case reshadefx::pass_blend_op::add: return VK_BLEND_OP_ADD;
            case reshadefx::pass_blend_op::subtract: return VK_BLEND_OP_SUBTRACT;
            case reshadefx::pass_blend_op::rev_subtract: return VK_BLEND_OP_REVERSE_SUBTRACT;
            case reshadefx::pass_blend_op::min: return VK_BLEND_OP_MIN;
            case reshadefx::pass_blend_op::max: return VK_BLEND_OP_MAX;
            default: return VK_BLEND_OP_ADD;
        }
    }

    VkBlendFactor ReshadeEffect::convertReshadeBlendFactor(reshadefx::pass_blend_func blendFactor)
    {
        switch (blendFactor)
        {
            case reshadefx::pass_blend_func::zero: return VK_BLEND_FACTOR_ZERO;
            case reshadefx::pass_blend_func::one: return VK_BLEND_FACTOR_ONE;
            case reshadefx::pass_blend_func::src_color: return VK_BLEND_FACTOR_SRC_COLOR;
            case reshadefx::pass_blend_func::src_alpha: return VK_BLEND_FACTOR_SRC_ALPHA;
            case reshadefx::pass_blend_func::inv_src_color: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
            case reshadefx::pass_blend_func::inv_src_alpha: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            case reshadefx::pass_blend_func::dst_alpha: return VK_BLEND_FACTOR_DST_ALPHA;
            case reshadefx::pass_blend_func::inv_dst_alpha: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
            case reshadefx::pass_blend_func::dst_color: return VK_BLEND_FACTOR_DST_COLOR;
            case reshadefx::pass_blend_func::inv_dst_color: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
            default: return VK_BLEND_FACTOR_ZERO;
        }
    }
} // namespace vkBasalt
