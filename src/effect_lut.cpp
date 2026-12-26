#include "effect_lut.hpp"

#include <array>
#include <cstring>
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
#include "lut_cube.hpp"

#include "stb_image.h"

#include "shader_sources.hpp"

namespace vkBasalt
{
    LutEffect::LutEffect(LogicalDevice*       pLogicalDevice,
                         VkFormat             format,
                         VkExtent2D           imageExtent,
                         std::vector<VkImage> inputImages,
                         std::vector<VkImage> outputImages,
                         Config*              pConfig)
    {
        vertexCode   = full_screen_triangle_vert;
        fragmentCode = lut_frag;

        std::string lutFile = pConfig->getOption<std::string>("lutFile");

        if (lutFile.empty())
            throw std::runtime_error("the option lutFile is not set");

        int                                       height = 0;
        LutCube                                   lutCube;
        std::unique_ptr<stbi_uc, void (*)(void*)> image(nullptr, stbi_image_free);
        const stbi_uc*                            pixels;

        int32_t usingPNG = (int32_t) (lutFile.find(".cube") == std::string::npos && lutFile.find(".CUBE") == std::string::npos);
        if (!usingPNG)
        {
            lutCube = LutCube(lutFile);
            pixels  = lutCube.colorCube.data();
            height  = lutCube.size;
        }
        else
        {
            int channels, width = 0;
            image.reset(stbi_load(lutFile.c_str(), &width, &height, &channels, STBI_rgb_alpha));
            pixels = image.get();
            if (!pixels)
                throw std::runtime_error("can't read the lut file " + lutFile);
            if (height < 2 || height > 256 || width != height * height)
                throw std::runtime_error("the lut file has the wrong size " + std::to_string(width) + "x" + std::to_string(height)
                                         + ", the width has to be the square of the height");
        }

        // images use the defaults of lutCube for the input
        struct
        {
            int32_t              size;
            int32_t              flipGB;
            std::array<float, 3> inputMin;
            std::array<float, 3> inputScale;
        } specData = {height, usingPNG, lutCube.inputMin, lutCube.inputScale};

        // every value has 4 bytes
        std::vector<VkSpecializationMapEntry> specMapEntrys(sizeof(specData) / 4);
        for (uint32_t i = 0; i < specMapEntrys.size(); i++)
        {
            specMapEntrys[i].constantID = i;
            specMapEntrys[i].offset     = 4 * i;
            specMapEntrys[i].size       = 4;
        }

        VkSpecializationInfo fragmentSpecializationInfo;
        fragmentSpecializationInfo.mapEntryCount = specMapEntrys.size();
        fragmentSpecializationInfo.pMapEntries   = specMapEntrys.data();
        fragmentSpecializationInfo.dataSize      = sizeof(specData);
        fragmentSpecializationInfo.pData         = &specData;

        pVertexSpecInfo   = nullptr;
        pFragmentSpecInfo = &fragmentSpecializationInfo;

        VkExtent3D lutImageExtent = {(uint32_t) height, (uint32_t) height, (uint32_t) height};

        lutImage = createImages(pLogicalDevice,
                                1,
                                lutImageExtent,
                                VK_FORMAT_R8G8B8A8_UNORM, // TODO search for format and save it
                                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                lutMemory)[0];

        if (!lutImage || !uploadToImage(pLogicalDevice, lutImage, lutImageExtent, height * height * height * 4, pixels))
        {
            // the destructor isn't called if the constructor fails
            pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, lutImage, nullptr);
            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, lutMemory, nullptr);
            throw std::runtime_error("there is not enough graphics memory for the lut");
        }

        lutImageView = createImageViews(pLogicalDevice, VK_FORMAT_R8G8B8A8_UNORM, std::vector<VkImage>(1, lutImage), VK_IMAGE_VIEW_TYPE_3D)[0];

        lutDescriptorSetLayout = createImageSamplerDescriptorSetLayout(pLogicalDevice, 1);
        descriptorSetLayouts.push_back(lutDescriptorSetLayout);

        VkDescriptorPoolSize imagePoolSize;
        imagePoolSize.type            = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        imagePoolSize.descriptorCount = 1;

        std::vector<VkDescriptorPoolSize> poolSizes = {imagePoolSize};

        lutDescriptorPool = createDescriptorPool(pLogicalDevice, poolSizes);

        init(pLogicalDevice, format, imageExtent, inputImages, outputImages, pConfig);

        lutDescriptorSet =
            allocateAndWriteImageSamplerDescriptorSets(pLogicalDevice,
                                                       lutDescriptorPool,
                                                       lutDescriptorSetLayout,
                                                       {sampler},
                                                       std::vector<std::vector<VkImageView>>(1, std::vector<VkImageView>(1, lutImageView)))[0];
    }
    LutEffect::~LutEffect()
    {
        pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, lutImageView, nullptr);
        pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, lutImage, nullptr);
        pLogicalDevice->vkd.DestroyDescriptorSetLayout(pLogicalDevice->device, lutDescriptorSetLayout, nullptr);
        pLogicalDevice->vkd.DestroyDescriptorPool(pLogicalDevice->device, lutDescriptorPool, nullptr);
        pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, lutMemory, nullptr);
    }
    void LutEffect::applyEffect(uint32_t imageIndex, VkCommandBuffer commandBuffer)
    {
        pLogicalDevice->vkd.CmdBindDescriptorSets(
            commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 1, 1, &(lutDescriptorSet), 0, nullptr);
        SimpleEffect::applyEffect(imageIndex, commandBuffer);
    }
} // namespace vkBasalt
