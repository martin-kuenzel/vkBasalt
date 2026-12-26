// Minimal vulkan application used by the integration tests.
//
// usage: client [--api none|1.0|...|1.4] [--features2] [--compute] [--press KEY]
//
// By default it presents a few frames, every one cleared to a different colour, to a headless surface
// and recreates the swapchain once. --press presses a key on the X server before the third frame.
// Exits with 0 when everything worked, 3 when a vulkan call failed
// and 77 when the system can't run it.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dlfcn.h>
#include <errno.h>
#include <sys/wait.h>

#include <vulkan/vulkan.h>

#define FRAMES 4 // per swapchain
#define MAX_IMAGES 16

#define CHECK(call) \
    do \
    { \
        VkResult r_ = (call); \
        if (r_ != VK_SUCCESS && r_ != VK_SUBOPTIMAL_KHR) \
        { \
            fprintf(stderr, "client: %s failed: %d\n", #call, r_); \
            exit(3); \
        } \
    } while (0)

static VkInstance       instance;
static VkPhysicalDevice physicalDevice;
static VkDevice         device;
static VkQueue          queue;
static uint32_t         queueFamily;

static void unsupported(const char* reason)
{
    printf("client: unsupported: %s\n", reason);
    exit(77);
}

static void initInstance(const char* api, bool present)
{
    int major = 1, minor = 0;
    if (api)
        sscanf(api, "%d.%d", &major, &minor);

    VkApplicationInfo appInfo = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "vkBasalt test", .apiVersion = VK_MAKE_API_VERSION(0, major, minor, 0)};
    const char*          extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME};
    VkInstanceCreateInfo info         = {.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                 .pApplicationInfo        = api ? &appInfo : NULL,
                                 .enabledExtensionCount   = present ? 2 : 0,
                                 .ppEnabledExtensionNames = extensions};

    VkResult result = vkCreateInstance(&info, NULL, &instance);
    if (result == VK_ERROR_EXTENSION_NOT_PRESENT)
        unsupported("no headless surface");
    if (result == VK_ERROR_INCOMPATIBLE_DRIVER)
        unsupported("no vulkan driver");
    CHECK(result);
}

static void initDevice(bool present, bool features2)
{
    uint32_t count  = 1;
    VkResult result = vkEnumeratePhysicalDevices(instance, &count, &physicalDevice);
    if (result != VK_INCOMPLETE)
        CHECK(result);
    if (!count)
        unsupported("no vulkan device");

    VkQueueFamilyProperties families[16];
    count = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, families);
    while (queueFamily < count && !(families[queueFamily].queueFlags & VK_QUEUE_GRAPHICS_BIT))
        queueFamily++;
    if (queueFamily == count)
        unsupported("no graphics queue");

    float                     priority  = 1.0f;
    VkDeviceQueueCreateInfo   queueInfo = {.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                         .queueFamilyIndex = queueFamily,
                                         .queueCount       = 1,
                                         .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures2 features  = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .features = {.robustBufferAccess = VK_TRUE}};
    const char*               extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo        info      = {.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                               .pNext                   = features2 ? &features : NULL,
                               .queueCreateInfoCount    = 1,
                               .pQueueCreateInfos       = &queueInfo,
                               .enabledExtensionCount   = present ? 1 : 0,
                               .ppEnabledExtensionNames = &extension};
    CHECK(vkCreateDevice(physicalDevice, &info, NULL, &device));
    vkGetDeviceQueue(device, queueFamily, 0, &queue);
}

// Opened at runtime, because the other tests don't need X11
static void pressKey(const char* key, bool press)
{
    void* x11  = dlopen("libX11.so.6", RTLD_NOW);
    void* xtst = dlopen("libXtst.so.6", RTLD_NOW);
    if (!x11 || !xtst)
        unsupported("no libX11 or libXtst");
    void* (*openDisplay)(const char*)                        = (void* (*)(const char*)) dlsym(x11, "XOpenDisplay");
    unsigned long (*stringToKeysym)(const char*)             = (unsigned long (*)(const char*)) dlsym(x11, "XStringToKeysym");
    unsigned char (*keysymToKeycode)(void*, unsigned long)   = (unsigned char (*)(void*, unsigned long)) dlsym(x11, "XKeysymToKeycode");
    int (*sync)(void*, int)                                  = (int (*)(void*, int)) dlsym(x11, "XSync");
    int (*fakeKeyEvent)(void*, unsigned, int, unsigned long) = (int (*)(void*, unsigned, int, unsigned long)) dlsym(xtst, "XTestFakeKeyEvent");

    static void* display;
    if (!display && !(display = openDisplay(NULL)))
        unsupported("no X server");
    fakeKeyEvent(display, keysymToKeycode(display, stringToKeysym(key)), press, 0);
    sync(display, 0);
}

static VkCommandPool createCommandPool(void)
{
    VkCommandPoolCreateInfo info = {.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                    .flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                    .queueFamilyIndex = queueFamily};
    VkCommandPool           pool;
    CHECK(vkCreateCommandPool(device, &info, NULL, &pool));
    return pool;
}

static VkCommandBuffer beginCommandBuffer(VkCommandPool pool)
{
    VkCommandBufferAllocateInfo info  = {.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                        .commandPool        = pool,
                                        .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                        .commandBufferCount = 1};
    VkCommandBufferBeginInfo    begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VkCommandBuffer             commandBuffer;
    CHECK(vkAllocateCommandBuffers(device, &info, &commandBuffer));
    CHECK(vkBeginCommandBuffer(commandBuffer, &begin));
    return commandBuffer;
}

static void recordClear(VkCommandBuffer commandBuffer, VkImage image, VkClearColorValue colour)
{
    VkImageSubresourceRange range   = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageMemoryBarrier    barrier = {.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                    .dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT,
                                    .oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED,
                                    .newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                    .image               = image,
                                    .subresourceRange    = range};
    vkCmdPipelineBarrier(
        commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
    vkCmdClearColorImage(commandBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &colour, 1, &range);
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = 0;
    barrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout     = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(
        commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
}

static VkSwapchainKHR createSwapchain(VkSurfaceKHR surface, VkSwapchainKHR oldSwapchain)
{
    VkSurfaceCapabilitiesKHR capabilities;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &capabilities));

    VkSwapchainCreateInfoKHR info = {.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
                                     .surface          = surface,
                                     .minImageCount    = capabilities.minImageCount,
                                     .imageFormat      = VK_FORMAT_B8G8R8A8_UNORM,
                                     .imageColorSpace  = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
                                     .imageExtent      = {64, 64},
                                     .imageArrayLayers = 1,
                                     .imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                     .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
                                     .preTransform     = capabilities.currentTransform,
                                     .compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
                                     .presentMode      = VK_PRESENT_MODE_FIFO_KHR,
                                     .clipped          = VK_TRUE,
                                     .oldSwapchain     = oldSwapchain};
    VkSwapchainKHR           swapchain;
    CHECK(vkCreateSwapchainKHR(device, &info, NULL, &swapchain));
    return swapchain;
}

// Everything the client needs itself is created after vkGetSwapchainImagesKHR, so that the first calls
// to the respective functions are the ones of vkBasalt, which is what the fault injection counts on.
static void presentFrames(VkSwapchainKHR swapchain, int firstFrame, const char* key)
{
    uint32_t imageCount = MAX_IMAGES;
    VkImage  images[MAX_IMAGES];
    CHECK(vkGetSwapchainImagesKHR(device, swapchain, &imageCount, NULL));
    if (imageCount > MAX_IMAGES)
        unsupported("too many swapchain images");
    CHECK(vkGetSwapchainImagesKHR(device, swapchain, &imageCount, images));

    VkCommandPool         pool          = createCommandPool();
    VkSemaphoreCreateInfo semaphoreInfo = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore           acquired, rendered;
    CHECK(vkCreateSemaphore(device, &semaphoreInfo, NULL, &acquired));
    CHECK(vkCreateSemaphore(device, &semaphoreInfo, NULL, &rendered));

    for (int frame = firstFrame; frame < firstFrame + FRAMES; frame++)
    {
        if (key && (frame == 2 || frame == 3))
            pressKey(key, frame == 2);

        uint32_t index;
        CHECK(vkAcquireNextImageKHR(device, swapchain, 5000000000ull, acquired, VK_NULL_HANDLE, &index));

        int               rgb[]         = {10 + 20 * frame, 200 - 20 * frame, 100};
        VkClearColorValue colour        = {{rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f, 1.0f}};
        VkCommandBuffer   commandBuffer = beginCommandBuffer(pool);
        recordClear(commandBuffer, images[index], colour);
        CHECK(vkEndCommandBuffer(commandBuffer));

        VkPipelineStageFlags waitStage  = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo         submitInfo = {.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                                   .waitSemaphoreCount   = 1,
                                   .pWaitSemaphores      = &acquired,
                                   .pWaitDstStageMask    = &waitStage,
                                   .commandBufferCount   = 1,
                                   .pCommandBuffers      = &commandBuffer,
                                   .signalSemaphoreCount = 1,
                                   .pSignalSemaphores    = &rendered};
        CHECK(vkQueueSubmit(queue, 1, &submitInfo, VK_NULL_HANDLE));

        VkPresentInfoKHR presentInfo = {.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                                        .waitSemaphoreCount = 1,
                                        .pWaitSemaphores    = &rendered,
                                        .swapchainCount     = 1,
                                        .pSwapchains        = &swapchain,
                                        .pImageIndices      = &index};
        CHECK(vkQueuePresentKHR(queue, &presentInfo));
        CHECK(vkQueueWaitIdle(queue));
        printf("client: frame %d %d %d\n", rgb[0], rgb[1], rgb[2]);
        fflush(stdout);
    }

    CHECK(vkDeviceWaitIdle(device));
    vkDestroySemaphore(device, acquired, NULL);
    vkDestroySemaphore(device, rendered, NULL);
    vkDestroyCommandPool(device, pool, NULL);
}

static void runPresent(const char* key)
{
    PFN_vkCreateHeadlessSurfaceEXT createSurface =
        (PFN_vkCreateHeadlessSurfaceEXT) vkGetInstanceProcAddr(instance, "vkCreateHeadlessSurfaceEXT");
    VkHeadlessSurfaceCreateInfoEXT info = {.sType = VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT};
    VkSurfaceKHR                   surface;
    CHECK(createSurface(instance, &info, NULL, &surface));

    VkBool32 supported;
    CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(physicalDevice, queueFamily, surface, &supported));
    if (!supported)
        unsupported("can't present to a headless surface");

    VkSwapchainKHR first = createSwapchain(surface, VK_NULL_HANDLE);
    presentFrames(first, 0, key);
    VkSwapchainKHR second = createSwapchain(surface, first);
    vkDestroySwapchainKHR(device, first, NULL);
    presentFrames(second, FRAMES, key);
    vkDestroySwapchainKHR(device, second, NULL);

    vkDestroySurfaceKHR(instance, surface, NULL);
}

static void runCompute(void)
{
    VkBufferCreateInfo bufferInfo = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 256, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer           buffer;
    CHECK(vkCreateBuffer(device, &bufferInfo, NULL, &buffer));

    VkMemoryRequirements             requirements;
    VkPhysicalDeviceMemoryProperties properties;
    vkGetBufferMemoryRequirements(device, buffer, &requirements);
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &properties);
    VkMemoryPropertyFlags flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t              type  = 0;
    while (!(requirements.memoryTypeBits & (1u << type)) || (properties.memoryTypes[type].propertyFlags & flags) != flags)
        type++;

    VkMemoryAllocateInfo allocateInfo = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = requirements.size, .memoryTypeIndex = type};
    VkDeviceMemory memory;
    uint32_t*      data;
    CHECK(vkAllocateMemory(device, &allocateInfo, NULL, &memory));
    CHECK(vkBindBufferMemory(device, buffer, memory, 0));
    CHECK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, (void**) &data));

    VkCommandPool   pool          = createCommandPool();
    VkCommandBuffer commandBuffer = beginCommandBuffer(pool);
    vkCmdFillBuffer(commandBuffer, buffer, 0, VK_WHOLE_SIZE, 0xBA5A17);
    CHECK(vkEndCommandBuffer(commandBuffer));
    VkSubmitInfo submitInfo = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &commandBuffer};
    CHECK(vkQueueSubmit(queue, 1, &submitInfo, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
    CHECK(data[63] == 0xBA5A17 ? VK_SUCCESS : VK_ERROR_UNKNOWN);

    vkDestroyCommandPool(device, pool, NULL);
    vkDestroyBuffer(device, buffer, NULL);
    vkFreeMemory(device, memory, NULL);
}

int main(int argc, char** argv)
{
    const char* api       = "1.1";
    const char* key       = NULL;
    bool        compute   = false;
    bool        features2 = false;
    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--api") && i + 1 < argc)
            api = strcmp(argv[++i], "none") ? argv[i] : NULL;
        else if (!strcmp(argv[i], "--press") && i + 1 < argc)
            key = argv[++i];
        else if (!strcmp(argv[i], "--compute"))
            compute = true;
        else if (!strcmp(argv[i], "--features2"))
            features2 = true;
        else
            return 2;
    }

    initInstance(api, !compute);
    initDevice(!compute, features2);
    if (compute)
        runCompute();
    else
        runPresent(key);
    vkDestroyDevice(device, NULL);
    vkDestroyInstance(instance, NULL);

    if (waitpid(-1, NULL, WNOHANG) != -1 || errno != ECHILD)
    {
        fprintf(stderr, "client: there is a child process that wasn't started by the client\n");
        return 3;
    }
    printf("client: done\n");
    return 0;
}
