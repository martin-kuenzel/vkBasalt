// Test only layer that sits between vkBasalt and the driver. It
// - lets the call chosen by PROBE_FAULT fail: "vkCreateImage:2" fails the 2nd call, "vkCreateImage:2+" also all later ones
// - prints the colour of one pixel of every image that really gets presented
// - prints the create infos it gets, to find out whether vkBasalt changed them
// - complains about invalid device create infos
// All output goes to stderr with the prefix "probe:". Only supports one instance with one device at a time.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#define EXPORT __attribute__((visibility("default")))

static PFN_vkGetInstanceProcAddr nextGipa;
static PFN_vkGetDeviceProcAddr   nextGdpa;
static VkInstance                instance;
static VkPhysicalDevice          physicalDevice;
static VkDevice                  device;
static uint32_t                  queueFamily;

static bool shouldFail(const char* function)
{
    static int  calls;
    const char* fault  = getenv("PROBE_FAULT");
    size_t      length = strlen(function);
    if (!fault || strncmp(fault, function, length) || fault[length] != ':')
        return false;

    char* end;
    long  nth = strtol(fault + length + 1, &end, 10);
    calls++;
    if (calls != nth && !(*end == '+' && calls > nth))
        return false;
    fprintf(stderr, "probe: injected failure of %s\n", function);
    return true;
}

// device functions that can fail, the results have to be allowed to be VK_ERROR_OUT_OF_DEVICE_MEMORY
#define FAULTABLE_CREATE(X, name, infoType, type) \
    X(name, (VkDevice d, const infoType* info, const VkAllocationCallbacks* allocator, type* out), (d, info, allocator, out))
#define FAULTABLE_FUNCTIONS(X) \
    FAULTABLE_CREATE(X, AllocateMemory, VkMemoryAllocateInfo, VkDeviceMemory) \
    X(AllocateCommandBuffers, (VkDevice d, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* out), (d, info, out)) \
    X(AllocateDescriptorSets, (VkDevice d, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out), (d, info, out)) \
    X(BindImageMemory, (VkDevice d, VkImage image, VkDeviceMemory memory, VkDeviceSize offset), (d, image, memory, offset)) \
    X(CreateGraphicsPipelines, \
      (VkDevice d, VkPipelineCache cache, uint32_t count, const VkGraphicsPipelineCreateInfo* infos, const VkAllocationCallbacks* allocator, VkPipeline* out), \
      (d, cache, count, infos, allocator, out)) \
    X(QueueSubmit, (VkQueue queue, uint32_t count, const VkSubmitInfo* infos, VkFence fence), (queue, count, infos, fence)) \
    FAULTABLE_CREATE(X, CreateCommandPool, VkCommandPoolCreateInfo, VkCommandPool) \
    FAULTABLE_CREATE(X, CreateDescriptorPool, VkDescriptorPoolCreateInfo, VkDescriptorPool) \
    FAULTABLE_CREATE(X, CreateDescriptorSetLayout, VkDescriptorSetLayoutCreateInfo, VkDescriptorSetLayout) \
    FAULTABLE_CREATE(X, CreateFence, VkFenceCreateInfo, VkFence) \
    FAULTABLE_CREATE(X, CreateFramebuffer, VkFramebufferCreateInfo, VkFramebuffer) \
    FAULTABLE_CREATE(X, CreateImage, VkImageCreateInfo, VkImage) \
    FAULTABLE_CREATE(X, CreateImageView, VkImageViewCreateInfo, VkImageView) \
    FAULTABLE_CREATE(X, CreatePipelineLayout, VkPipelineLayoutCreateInfo, VkPipelineLayout) \
    FAULTABLE_CREATE(X, CreateRenderPass, VkRenderPassCreateInfo, VkRenderPass) \
    FAULTABLE_CREATE(X, CreateSampler, VkSamplerCreateInfo, VkSampler) \
    FAULTABLE_CREATE(X, CreateSemaphore, VkSemaphoreCreateInfo, VkSemaphore) \
    FAULTABLE_CREATE(X, CreateShaderModule, VkShaderModuleCreateInfo, VkShaderModule)

#define DEFINE_FAULTABLE(name, parameters, arguments) \
    static VKAPI_ATTR VkResult VKAPI_CALL probe_##name parameters \
    { \
        if (shouldFail("vk" #name)) \
            return VK_ERROR_OUT_OF_DEVICE_MEMORY; \
        return ((PFN_vk##name) nextGdpa(device, "vk" #name)) arguments; \
    }
FAULTABLE_FUNCTIONS(DEFINE_FAULTABLE)

#define NEXT(name) ((PFN_vk##name) nextGdpa(device, "vk" #name))
#define CHECK(call) \
    do \
    { \
        if ((call) != VK_SUCCESS) \
        { \
            fprintf(stderr, "probe: %s failed\n", #call); \
            abort(); \
        } \
    } while (0)

static void printPixel(VkQueue queue, VkImage image)
{
    VkBufferCreateInfo bufferInfo = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 4, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer           buffer;
    CHECK(NEXT(CreateBuffer)(device, &bufferInfo, NULL, &buffer));

    VkMemoryRequirements             requirements;
    VkPhysicalDeviceMemoryProperties properties;
    NEXT(GetBufferMemoryRequirements)(device, buffer, &requirements);
    ((PFN_vkGetPhysicalDeviceMemoryProperties) nextGipa(instance, "vkGetPhysicalDeviceMemoryProperties"))(physicalDevice, &properties);
    VkMemoryPropertyFlags flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t              type  = 0;
    while (!(requirements.memoryTypeBits & (1u << type)) || (properties.memoryTypes[type].propertyFlags & flags) != flags)
        type++;

    VkMemoryAllocateInfo memoryInfo = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = requirements.size, .memoryTypeIndex = type};
    VkDeviceMemory memory;
    uint8_t*       bgra;
    CHECK(NEXT(AllocateMemory)(device, &memoryInfo, NULL, &memory));
    CHECK(NEXT(BindBufferMemory)(device, buffer, memory, 0));
    CHECK(NEXT(MapMemory)(device, memory, 0, VK_WHOLE_SIZE, 0, (void**) &bgra));

    VkCommandPoolCreateInfo poolInfo = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = queueFamily};
    VkCommandPool           pool;
    CHECK(NEXT(CreateCommandPool)(device, &poolInfo, NULL, &pool));
    VkCommandBufferAllocateInfo allocateInfo = {.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                                .commandPool        = pool,
                                                .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                                .commandBufferCount = 1};
    VkCommandBuffer             commandBuffer;
    CHECK(NEXT(AllocateCommandBuffers)(device, &allocateInfo, &commandBuffer));
    *(void**) commandBuffer = *(void**) device; // the loader only does this for command buffers of the application

    VkCommandBufferBeginInfo beginInfo = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(NEXT(BeginCommandBuffer)(commandBuffer, &beginInfo));
    VkImageMemoryBarrier barrier = {.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                    .srcAccessMask       = VK_ACCESS_MEMORY_WRITE_BIT,
                                    .dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT,
                                    .oldLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                    .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                    .image               = image,
                                    .subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    NEXT(CmdPipelineBarrier)
    (commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
    VkBufferImageCopy region = {
        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageOffset = {20, 20, 0}, .imageExtent = {1, 1, 1}};
    NEXT(CmdCopyImageToBuffer)(commandBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = 0;
    barrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.newLayout     = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    NEXT(CmdPipelineBarrier)
    (commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
    CHECK(NEXT(EndCommandBuffer)(commandBuffer));

    // Waiting for the queue makes the semaphores of the present irrelevant, they are left for the real present.
    VkSubmitInfo submitInfo = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &commandBuffer};
    CHECK(NEXT(QueueWaitIdle)(queue));
    CHECK(NEXT(QueueSubmit)(queue, 1, &submitInfo, VK_NULL_HANDLE));
    CHECK(NEXT(QueueWaitIdle)(queue));
    fprintf(stderr, "probe: frame %d %d %d\n", bgra[2], bgra[1], bgra[0]);

    NEXT(DestroyCommandPool)(device, pool, NULL);
    NEXT(DestroyBuffer)(device, buffer, NULL);
    NEXT(FreeMemory)(device, memory, NULL);
}

static VKAPI_ATTR VkResult VKAPI_CALL probe_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* info)
{
    for (uint32_t i = 0; i < info->swapchainCount; i++)
    {
        VkImage  images[16];
        uint32_t count = 16;
        CHECK(NEXT(GetSwapchainImagesKHR)(device, info->pSwapchains[i], &count, images));
        printPixel(queue, images[info->pImageIndices[i]]);
    }
    return NEXT(QueuePresentKHR)(queue, info);
}

static void printChain(const void* pNext)
{
    for (const VkBaseInStructure* next = pNext; next; next = next->pNext)
        fprintf(stderr, " pNext %d", next->sType);
    fprintf(stderr, "\n");
}

static VKAPI_ATTR VkResult VKAPI_CALL
probe_CreateSwapchainKHR(VkDevice d, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* out)
{
    if (shouldFail("vkCreateSwapchainKHR"))
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    fprintf(stderr, "probe: info: swapchain: flags %x images %u format %d usage %x sharing %d", info->flags, info->minImageCount, info->imageFormat,
            info->imageUsage, info->imageSharingMode);
    printChain(info->pNext);
    VkSwapchainCreateInfoKHR modified = *info;
    modified.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    return NEXT(CreateSwapchainKHR)(d, &modified, allocator, out);
}

static void checkDeviceCreateInfo(const VkDeviceCreateInfo* info)
{
    bool swapchain = false, mutableFormat = false;
    for (uint32_t i = 0; i < info->enabledExtensionCount; i++)
    {
        swapchain |= !strcmp(info->ppEnabledExtensionNames[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        mutableFormat |= !strcmp(info->ppEnabledExtensionNames[i], VK_KHR_SWAPCHAIN_MUTABLE_FORMAT_EXTENSION_NAME);
    }
    if (mutableFormat && !swapchain)
        fprintf(stderr, "probe: invalid: VK_KHR_swapchain_mutable_format without VK_KHR_swapchain\n");

    const VkPhysicalDeviceFeatures* features = info->pEnabledFeatures;
    for (const VkBaseInStructure* next = info->pNext; next; next = next->pNext)
    {
        if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
            features = &((const VkPhysicalDeviceFeatures2*) next)->features;
        if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 && info->pEnabledFeatures)
            fprintf(stderr, "probe: invalid: pEnabledFeatures together with VkPhysicalDeviceFeatures2\n");
    }

    fprintf(stderr, "probe: info: device: features %s gather %d", features ? "set" : "null", features && features->shaderImageGatherExtended);
    for (uint32_t i = 0; i < info->enabledExtensionCount; i++)
        fprintf(stderr, " %s", info->ppEnabledExtensionNames[i]);
    printChain(info->pNext);
}

static VKAPI_ATTR VkResult VKAPI_CALL
probe_CreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* allocator, VkDevice* out)
{
    VkLayerDeviceCreateInfo* link = (VkLayerDeviceCreateInfo*) info->pNext;
    while (link->sType != VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO || link->function != VK_LAYER_LINK_INFO)
        link = (VkLayerDeviceCreateInfo*) link->pNext;

    checkDeviceCreateInfo(info);
    PFN_vkCreateDevice create = (PFN_vkCreateDevice) link->u.pLayerInfo->pfnNextGetInstanceProcAddr(instance, "vkCreateDevice");
    nextGdpa                  = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    link->u.pLayerInfo        = link->u.pLayerInfo->pNext;
    physicalDevice            = physical;
    queueFamily               = info->pQueueCreateInfos[0].queueFamilyIndex;
    if (shouldFail("vkCreateDevice"))
        return VK_ERROR_INITIALIZATION_FAILED;

    VkResult result = create(physical, info, allocator, out);
    if (result == VK_SUCCESS)
        device = *out;
    return result;
}

static VKAPI_ATTR VkResult VKAPI_CALL
probe_CreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* out)
{
    VkLayerInstanceCreateInfo* link = (VkLayerInstanceCreateInfo*) info->pNext;
    while (link->sType != VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO || link->function != VK_LAYER_LINK_INFO)
        link = (VkLayerInstanceCreateInfo*) link->pNext;

    if (info->pApplicationInfo)
        fprintf(stderr, "probe: info: instance: api %x", info->pApplicationInfo->apiVersion);
    else
        fprintf(stderr, "probe: info: instance: no application info");
    printChain(info->pNext);
    nextGipa           = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    if (shouldFail("vkCreateInstance"))
        return VK_ERROR_INITIALIZATION_FAILED;

    VkResult result = ((PFN_vkCreateInstance) nextGipa(NULL, "vkCreateInstance"))(info, allocator, out);
    if (result == VK_SUCCESS)
        instance = *out;
    return result;
}

#define RETURN_PROBE(function, ...) \
    if (!strcmp(name, "vk" #function)) \
        return (PFN_vkVoidFunction) &probe_##function;

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL probe_GetDeviceProcAddr(VkDevice d, const char* name)
{
    RETURN_PROBE(GetDeviceProcAddr)
    PFN_vkVoidFunction next = nextGdpa(d, name);
    if (!next)
        return NULL;
    RETURN_PROBE(CreateSwapchainKHR)
    RETURN_PROBE(QueuePresentKHR)
    FAULTABLE_FUNCTIONS(RETURN_PROBE)
    return next;
}

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL probe_GetInstanceProcAddr(VkInstance i, const char* name)
{
    RETURN_PROBE(GetInstanceProcAddr)
    RETURN_PROBE(GetDeviceProcAddr)
    RETURN_PROBE(CreateInstance)
    RETURN_PROBE(CreateDevice)
    RETURN_PROBE(CreateSwapchainKHR)
    RETURN_PROBE(QueuePresentKHR)
    FAULTABLE_FUNCTIONS(RETURN_PROBE)
    return i ? nextGipa(i, name) : NULL;
}
