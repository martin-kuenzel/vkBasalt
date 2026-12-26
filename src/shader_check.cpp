// vkbasalt-shader-check: finds out whether ReShade shaders work with vkBasalt on this machine. See docs/shader-check.md.
//
// Every shader is checked in its own process, because a shader can crash or hang the graphics driver.
// The main process never uses Vulkan and has only one thread, so that it can always fork.

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <getopt.h>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "vulkan_include.hpp"

#include "command_buffer.hpp"
#include "config.hpp"
#include "effect_reshade.hpp"
#include "fake_swapchain.hpp"
#include "image.hpp"
#include "logger.hpp"
#include "logical_device.hpp"
#include "vkdispatch.hpp"

namespace vkBasalt
{
    namespace
    {
        // The logger reads its environment variables when it is created, so this has to be done before that.
        // The reason for a failure is part of the result, so by default only the errors of Vulkan are interesting.
        [[maybe_unused]] const int defaultLogLevel = setenv("VKBASALT_LOG_LEVEL", "error", 0);
        // The terminal is enough for a command line tool
        [[maybe_unused]] const int noNotifications = setenv("VKBASALT_NOTIFY", "0", 1);
    } // namespace

    Logger Logger::s_instance;

    namespace
    {
        using Clock = std::chrono::steady_clock;

        constexpr VkFormat   IMAGE_FORMAT = VK_FORMAT_B8G8R8A8_UNORM;
        constexpr VkExtent2D IMAGE_EXTENT = {1920, 1080};
        constexpr uint32_t   IMAGE_COUNT  = 2; // of the pretended swapchain
        constexpr uint32_t   FRAME_COUNT  = 3;
        constexpr unsigned   MAX_JOBS     = 4; // that use the graphics card

        struct Options
        {
            bool                     render  = true;
            int                      timeout = 30; // in seconds
            std::string              includePath;
            std::string              texturePath;
            std::vector<std::string> files;
        };

        // A problem that is not caused by the shader
        struct SetupError : std::runtime_error
        {
            using std::runtime_error::runtime_error;
        };

        void checkSetup(VkResult result, const std::string& function)
        {
            if (result != VK_SUCCESS)
                throw SetupError(function + " failed with the error " + std::to_string(result));
        }

        // ---- the part that uses Vulkan, only used in child processes ----

        class Vulkan
        {
        public:
            Vulkan();
            ~Vulkan();

            // The best one that works. Returns its index, the order is always the same.
            size_t createBestDevice();
            void   createDevice(size_t index);
            // Waits until the commands are done, the main process takes care of the time limit
            VkResult submit(VkCommandBuffer commandBuffer);

            LogicalDevice* getDevice()
            {
                return &device;
            }
            std::string getDeviceName() const;

        private:
            struct Candidate
            {
                VkPhysicalDevice physicalDevice;
                uint32_t         queueFamilyIndex;
                int              rank;
            };

            PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
            LogicalDevice             device              = {};
            VkFence                   fence               = VK_NULL_HANDLE;
            bool                      hasSurface          = false;
            std::vector<Candidate>    candidates;

            template<typename T>
            T getFunction(const char* name)
            {
                T function = (T) getInstanceProcAddr(device.instance, name);
                if (!function)
                    throw SetupError(std::string("the Vulkan loader has no ") + name);
                return function;
            }
            void findCandidates();
        };

        Vulkan::Vulkan()
        {
            // not linked, so that the program also works without Vulkan
            void* library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
            if (!library)
                throw SetupError(std::string("can't load the Vulkan loader: ") + dlerror());
            getInstanceProcAddr = (PFN_vkGetInstanceProcAddr) dlsym(library, "vkGetInstanceProcAddr");
            if (!getInstanceProcAddr)
                throw SetupError("the Vulkan loader has no vkGetInstanceProcAddr");

            // the images use the layout for presenting, that belongs to the extensions for swapchains
            auto     enumerateExtensions = getFunction<PFN_vkEnumerateInstanceExtensionProperties>("vkEnumerateInstanceExtensionProperties");
            uint32_t count               = 0;
            enumerateExtensions(nullptr, &count, nullptr);
            std::vector<VkExtensionProperties> extensions(count);
            enumerateExtensions(nullptr, &count, extensions.data());
            hasSurface                = std::any_of(extensions.begin(), extensions.end(), [](const VkExtensionProperties& extension) {
                return extension.extensionName == std::string(VK_KHR_SURFACE_EXTENSION_NAME);
            });
            const char* extensionName = VK_KHR_SURFACE_EXTENSION_NAME;

            VkApplicationInfo applicationInfo = {};
            applicationInfo.sType             = VK_STRUCTURE_TYPE_APPLICATION_INFO;
            applicationInfo.pApplicationName  = "vkbasalt-shader-check";
            applicationInfo.apiVersion        = VK_API_VERSION_1_1; // the layer uses at least this one

            VkInstanceCreateInfo createInfo    = {};
            createInfo.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
            createInfo.pApplicationInfo        = &applicationInfo;
            createInfo.enabledExtensionCount   = hasSurface;
            createInfo.ppEnabledExtensionNames = &extensionName;

            checkSetup(getFunction<PFN_vkCreateInstance>("vkCreateInstance")(&createInfo, nullptr, &device.instance), "vkCreateInstance");
            fillDispatchTableInstance(device.instance, getInstanceProcAddr, &device.vki);
            findCandidates();
        }

        Vulkan::~Vulkan()
        {
            if (device.device)
            {
                device.vkd.DestroyFence(device.device, fence, nullptr);
                device.vkd.DestroyCommandPool(device.device, device.commandPool, nullptr);
                device.vkd.DestroyDevice(device.device, nullptr);
            }
            device.vki.DestroyInstance(device.instance, nullptr);
        }

        void Vulkan::findCandidates()
        {
            auto     enumeratePhysicalDevices = getFunction<PFN_vkEnumeratePhysicalDevices>("vkEnumeratePhysicalDevices");
            uint32_t count                    = 0;
            enumeratePhysicalDevices(device.instance, &count, nullptr);
            std::vector<VkPhysicalDevice> physicalDevices(count);
            enumeratePhysicalDevices(device.instance, &count, physicalDevices.data());
            physicalDevices.resize(count);

            for (VkPhysicalDevice physicalDevice : physicalDevices)
            {
                VkPhysicalDeviceProperties properties;
                device.vki.GetPhysicalDeviceProperties(physicalDevice, &properties);

                int rank;
                switch (properties.deviceType)
                {
                    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: rank = 0; break;
                    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: rank = 1; break;
                    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: rank = 2; break;
                    case VK_PHYSICAL_DEVICE_TYPE_CPU: rank = 3; break;
                    default: rank = 4; break;
                }

                uint32_t familyCount = 0;
                device.vki.GetPhysicalDeviceQueueFamilyProperties(physicalDevice, &familyCount, nullptr);
                std::vector<VkQueueFamilyProperties> families(familyCount);
                device.vki.GetPhysicalDeviceQueueFamilyProperties(physicalDevice, &familyCount, families.data());
                for (uint32_t i = 0; i < familyCount; i++)
                {
                    if (families[i].queueCount && (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
                    {
                        candidates.push_back({physicalDevice, i, rank});
                        break;
                    }
                }
            }
            std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.rank < b.rank; });
        }

        size_t Vulkan::createBestDevice()
        {
            for (size_t i = 0; i < candidates.size(); i++)
            {
                try
                {
                    createDevice(i);
                    return i;
                }
                catch (const SetupError& e)
                {
                    Logger::warn(e.what());
                }
            }
            throw SetupError("there is no usable Vulkan device");
        }

        // Like vkBasalt_CreateDevice
        void Vulkan::createDevice(size_t index)
        {
            if (index >= candidates.size())
                throw SetupError("the Vulkan device is gone");
            device.physicalDevice   = candidates[index].physicalDevice;
            device.queueFamilyIndex = candidates[index].queueFamilyIndex;

            uint32_t count = 0;
            device.vki.EnumerateDeviceExtensionProperties(device.physicalDevice, nullptr, &count, nullptr);
            std::vector<VkExtensionProperties> extensions(count);
            device.vki.EnumerateDeviceExtensionProperties(device.physicalDevice, nullptr, &count, extensions.data());

            std::vector<const char*> extensionNames;
            for (const VkExtensionProperties& extension : extensions)
            {
                std::string name = extension.extensionName;
                if (name == VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME || (name == VK_KHR_SWAPCHAIN_EXTENSION_NAME && hasSurface))
                    extensionNames.push_back(extension.extensionName);
            }

            float                   priority        = 1.0f;
            VkDeviceQueueCreateInfo queueCreateInfo = {};
            queueCreateInfo.sType                   = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            queueCreateInfo.queueFamilyIndex        = device.queueFamilyIndex;
            queueCreateInfo.queueCount              = 1;
            queueCreateInfo.pQueuePriorities        = &priority;

            VkPhysicalDeviceFeatures features  = {};
            features.shaderImageGatherExtended = VK_TRUE;

            VkDeviceCreateInfo createInfo      = {};
            createInfo.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
            createInfo.queueCreateInfoCount    = 1;
            createInfo.pQueueCreateInfos       = &queueCreateInfo;
            createInfo.enabledExtensionCount   = extensionNames.size();
            createInfo.ppEnabledExtensionNames = extensionNames.data();
            createInfo.pEnabledFeatures        = &features;

            auto     createFunction = getFunction<PFN_vkCreateDevice>("vkCreateDevice");
            VkResult result         = createFunction(device.physicalDevice, &createInfo, nullptr, &device.device);
            if (result != VK_SUCCESS)
                device.device = VK_NULL_HANDLE;
            checkSetup(result, "vkCreateDevice");

            fillDispatchTableDevice(device.device, getFunction<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr"), &device.vkd);
            device.vkd.GetDeviceQueue(device.device, device.queueFamilyIndex, 0, &device.queue);

            VkCommandPoolCreateInfo poolCreateInfo = {};
            poolCreateInfo.sType                   = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            poolCreateInfo.flags                   = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            poolCreateInfo.queueFamilyIndex        = device.queueFamilyIndex;
            checkSetup(device.vkd.CreateCommandPool(device.device, &poolCreateInfo, nullptr, &device.commandPool), "vkCreateCommandPool");

            VkFenceCreateInfo fenceCreateInfo = {};
            fenceCreateInfo.sType             = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            checkSetup(device.vkd.CreateFence(device.device, &fenceCreateInfo, nullptr, &fence), "vkCreateFence");
        }

        std::string Vulkan::getDeviceName() const
        {
            VkPhysicalDeviceProperties properties;
            device.vki.GetPhysicalDeviceProperties(device.physicalDevice, &properties);
            return properties.deviceName;
        }

        VkResult Vulkan::submit(VkCommandBuffer commandBuffer)
        {
            VkSubmitInfo submitInfo       = {};
            submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            submitInfo.commandBufferCount = 1;
            submitInfo.pCommandBuffers    = &commandBuffer;

            VkResult result = device.vkd.QueueSubmit(device.queue, 1, &submitInfo, fence);
            if (result == VK_SUCCESS)
                result = device.vkd.WaitForFences(device.device, 1, &fence, VK_TRUE, UINT64_MAX);
            if (result == VK_SUCCESS)
                result = device.vkd.ResetFences(device.device, 1, &fence);
            return result;
        }

        // The images that the layer would give to the only effect
        class Images
        {
        public:
            explicit Images(Vulkan& vulkan);
            ~Images();

            std::vector<VkImage> input;
            std::vector<VkImage> output;

        private:
            LogicalDevice* pLogicalDevice;
            VkDeviceMemory memory = VK_NULL_HANDLE;
        };

        Images::Images(Vulkan& vulkan) : pLogicalDevice(vulkan.getDevice())
        {
            VkSwapchainCreateInfoKHR createInfo = {};
            createInfo.sType                    = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
            createInfo.imageFormat              = IMAGE_FORMAT;
            createInfo.imageExtent              = IMAGE_EXTENT;
            createInfo.imageArrayLayers         = 1;
            createInfo.imageUsage               = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            createInfo.imageSharingMode         = VK_SHARING_MODE_EXCLUSIVE;

            std::vector<VkImage> images = createFakeSwapchainImages(pLogicalDevice, createInfo, IMAGE_COUNT * 2, memory);
            if (images.size() != IMAGE_COUNT * 2 || memory == VK_NULL_HANDLE)
                throw SetupError("can't create the images");
            input.assign(images.begin(), images.begin() + IMAGE_COUNT);
            output.assign(images.begin() + IMAGE_COUNT, images.end());

            // gradients with edges, so that all kinds of shaders have something to do
            for (uint32_t i = 0; i < IMAGE_COUNT; i++)
            {
                std::vector<unsigned char> pixels;
                pixels.reserve(size_t(4) * IMAGE_EXTENT.width * IMAGE_EXTENT.height);
                for (uint32_t y = 0; y < IMAGE_EXTENT.height; y++)
                {
                    for (uint32_t x = 0; x < IMAGE_EXTENT.width; x++)
                    {
                        bool dark = ((x + 5 * i) / 60 + y / 45) % 2;
                        for (uint32_t value : {x * 255 / IMAGE_EXTENT.width, y * 255 / IMAGE_EXTENT.height, (x + y) % 256})
                        {
                            pixels.push_back(dark ? value / 4 : value);
                        }
                        pixels.push_back(255);
                    }
                }
                if (!uploadToImage(pLogicalDevice, input[i], {IMAGE_EXTENT.width, IMAGE_EXTENT.height, 1}, pixels.size(), pixels.data()))
                    throw SetupError("can't upload the picture");
            }

            VkCommandBuffer          commandBuffer = allocateCommandBuffer(pLogicalDevice, 1)[0];
            VkCommandBufferBeginInfo beginInfo     = {};
            beginInfo.sType                        = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            checkSetup(pLogicalDevice->vkd.BeginCommandBuffer(commandBuffer, &beginInfo), "vkBeginCommandBuffer");
            for (VkImage image : input)
            {
                VkImageMemoryBarrier barrier = {};
                barrier.sType                = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                barrier.srcAccessMask        = VK_ACCESS_MEMORY_WRITE_BIT;
                barrier.dstAccessMask        = VK_ACCESS_MEMORY_READ_BIT;
                barrier.oldLayout            = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                barrier.newLayout            = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
                barrier.srcQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex  = VK_QUEUE_FAMILY_IGNORED;
                barrier.image                = image;
                barrier.subresourceRange     = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                pLogicalDevice->vkd.CmdPipelineBarrier(
                    commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            }
            checkSetup(pLogicalDevice->vkd.EndCommandBuffer(commandBuffer), "vkEndCommandBuffer");

            // this also shows whether the device works at all
            checkSetup(vulkan.submit(commandBuffer), "uploading the picture");
            pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device, pLogicalDevice->commandPool, 1, &commandBuffer);
        }

        Images::~Images()
        {
            for (const std::vector<VkImage>& images : {input, output})
            {
                for (VkImage image : images)
                {
                    pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, nullptr);
                }
            }
            pLogicalDevice->vkd.FreeMemory(pLogicalDevice->device, memory, nullptr);
        }

        void renderShader(Vulkan& vulkan, Images& images, Config& config, const std::string& file)
        {
            LogicalDevice*          pLogicalDevice = vulkan.getDevice();
            std::shared_ptr<Effect> pEffect =
                std::make_shared<ReshadeEffect>(pLogicalDevice, IMAGE_FORMAT, IMAGE_EXTENT, images.input, images.output, &config, "shader", file);

            // there is no depth image, like in the layer without depthCapture
            std::vector<VkCommandBuffer> commandBuffers = allocateCommandBuffer(pLogicalDevice, IMAGE_COUNT);
            writeCommandBuffers(pLogicalDevice, {pEffect}, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_FORMAT_UNDEFINED, commandBuffers);

            for (uint32_t i = 0; i < FRAME_COUNT; i++)
            {
                pEffect->updateEffect();
                VkResult result = vulkan.submit(commandBuffers[i % IMAGE_COUNT]);
                if (result == VK_ERROR_DEVICE_LOST)
                    throw std::runtime_error("the graphics driver stopped working while rendering (device lost)");
                if (result != VK_SUCCESS)
                    throw std::runtime_error("the graphics driver reported the error " + std::to_string(result) + " while rendering");
            }
            pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device, pLogicalDevice->commandPool, commandBuffers.size(), commandBuffers.data());
        }

        // Finds everything that is wrong with the shader itself, for a device that supports everything
        void compileShader(Config& config, const std::string& file)
        {
            LogicalDevice device                   = {};
            device.vki.GetPhysicalDeviceProperties = [](VkPhysicalDevice, VkPhysicalDeviceProperties* pProperties) {
                *pProperties                                           = {};
                pProperties->limits.maxImageDimension2D                = 16384; // of nearly all graphics cards
                pProperties->limits.maxPerStageDescriptorSamplers      = UINT32_MAX;
                pProperties->limits.maxPerStageDescriptorSampledImages = UINT32_MAX;
                pProperties->limits.maxColorAttachments                = 8;
            };
            device.vki.GetPhysicalDeviceFormatProperties = [](VkPhysicalDevice, VkFormat, VkFormatProperties* pProperties) {
                pProperties->linearTilingFeatures  = VK_FORMAT_FEATURE_FLAG_BITS_MAX_ENUM;
                pProperties->optimalTilingFeatures = VK_FORMAT_FEATURE_FLAG_BITS_MAX_ENUM;
                pProperties->bufferFeatures        = VK_FORMAT_FEATURE_FLAG_BITS_MAX_ENUM;
            };
            ReshadeEffect::checkShader(&device, IMAGE_FORMAT, IMAGE_EXTENT, &config, file);
        }

        // ---- the child processes ----

        // The child sends these characters to the main process, the last three are followed by a text
        enum Message : char
        {
            SETUP    = 's', // the shader is compiled, Vulkan is initialized
            RENDER   = 'r', // from now on the graphics driver works with the shader
            OK       = 'O',
            FAILED   = 'F',
            INTERNAL = 'I', // not the fault of the shader
        };

        void send(int fd, Message type, const std::string& text = "")
        {
            // short enough for the buffer of a pipe
            std::string message = char(type) + text.substr(0, 4000);
            while (write(fd, message.data(), message.size()) < 0 && errno == EINTR)
            {
            }
        }

        void checkShader(const Options& options, const std::string& file, std::optional<size_t> deviceIndex, int fd)
        {
            try
            {
                Config config;
                config.setOption("reshadeIncludePath", options.includePath);
                config.setOption("reshadeTexturePath", options.texturePath);

                compileShader(config, file);
                if (deviceIndex)
                {
                    send(fd, SETUP);
                    Vulkan vulkan;
                    vulkan.createDevice(*deviceIndex);
                    Images images(vulkan);
                    send(fd, RENDER);
                    renderShader(vulkan, images, config, file);
                    send(fd, OK);
                    return;
                }
                send(fd, OK);
            }
            catch (const SetupError& e)
            {
                send(fd, INTERNAL, e.what());
            }
            catch (const std::bad_alloc&)
            {
                send(fd, FAILED, "needs too much memory");
            }
            catch (const std::exception& e)
            {
                send(fd, FAILED, e.what());
            }
        }

        void probeDevice(int fd)
        {
            try
            {
                Vulkan      vulkan;
                std::string index = std::to_string(vulkan.createBestDevice());
                send(fd, OK, index + " " + vulkan.getDeviceName());
            }
            catch (const std::exception& e)
            {
                send(fd, INTERNAL, e.what());
            }
        }

        // ---- the main process ----

        struct Task
        {
            // in the child, the parameter is the pipe to the main process
            std::function<void(int)> function;

            pid_t             pid = -1;
            int               fd  = -1;
            Clock::time_point deadline;
            std::string       messages;
            std::string       killReason; // if it was killed by this program

            bool        done    = false;
            Message     result  = INTERNAL;
            std::string text    = "";
            bool        compile = false; // the problem was found by compiling, without the graphics driver
            bool        timeout = false;
        };

        volatile std::sig_atomic_t receivedSignal = 0;

        const int handledSignals[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT};

        void handleSignals(void (*handler)(int))
        {
            for (int signal : handledSignals)
            {
                struct sigaction action = {};
                sigaction(signal, nullptr, &action);
                // e.g. nohup
                if (action.sa_handler == SIG_IGN)
                    continue;
                action            = {};
                action.sa_handler = handler;
                sigaction(signal, &action, nullptr);
            }
        }

        void start(Task& task, int timeout)
        {
            task.messages.clear();
            task.killReason.clear();
            task.done     = false;
            task.timeout  = false;
            task.deadline = Clock::now() + std::chrono::seconds(timeout);

            int pipeFds[2];
            if (pipe2(pipeFds, O_CLOEXEC) != 0)
            {
                task.done   = true;
                task.result = INTERNAL;
                task.text   = std::string("can't create a pipe: ") + std::strerror(errno);
                return;
            }

            pid_t parent = getpid();
            task.pid     = fork();
            if (task.pid == 0)
            {
                // own group, so that everything the driver might start can be killed as well
                setpgid(0, 0);
                prctl(PR_SET_PDEATHSIG, SIGKILL);
                if (getppid() != parent)
                    _exit(1);
                handleSignals(SIG_DFL);
                signal(SIGPIPE, SIG_DFL);
                signal(SIGTTOU, SIG_IGN); // the terminal belongs to the group of the main process

                // Crashes are expected, so there should be no core dumps. 1 also stops the ones that are piped to a program.
                struct rlimit coreLimit = {};
                getrlimit(RLIMIT_CORE, &coreLimit);
                coreLimit.rlim_cur = std::min<rlim_t>(coreLimit.rlim_max, 1);
                setrlimit(RLIMIT_CORE, &coreLimit);

                // if the memory runs out, it should hit this process and not the desktop
                if (int fd = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC); fd >= 0)
                {
                    [[maybe_unused]] ssize_t written = write(fd, "1000", 4);
                    close(fd);
                }

                // drivers must not write to the output
                dup2(STDERR_FILENO, STDOUT_FILENO);
                if (int fd = open("/dev/null", O_RDONLY | O_CLOEXEC); fd >= 0)
                    dup2(fd, STDIN_FILENO);

                close(pipeFds[0]);
                task.function(pipeFds[1]);
                std::fflush(nullptr);
                _exit(0);
            }

            int error = errno;
            close(pipeFds[1]);
            if (task.pid < 0)
            {
                close(pipeFds[0]);
                task.done   = true;
                task.result = INTERNAL;
                task.text   = std::string("can't start a process: ") + std::strerror(error);
                return;
            }
            setpgid(task.pid, task.pid); // both processes do it, because either can be first
            fcntl(pipeFds[0], F_SETFL, O_NONBLOCK);
            task.fd = pipeFds[0];
        }

        void killTask(const Task& task)
        {
            kill(-task.pid, SIGKILL);
            kill(task.pid, SIGKILL);
        }

        // Returns false if there will be no more messages
        bool readMessages(Task& task)
        {
            char buffer[4096];
            while (true)
            {
                ssize_t size = read(task.fd, buffer, sizeof(buffer));
                if (size > 0)
                    task.messages.append(buffer, size);
                else if (size == 0)
                    return false;
                else if (errno != EINTR)
                    return errno == EAGAIN;
            }
        }

        // Sets the result after the process has ended
        void finish(Task& task, int status)
        {
            readMessages(task);
            close(task.fd);
            task.fd   = -1;
            task.done = true;
            // whatever is left of its group
            kill(-task.pid, SIGKILL);

            size_t begin  = task.messages.find_first_not_of({SETUP, RENDER});
            bool   render = task.messages.starts_with(std::string{SETUP, RENDER});
            bool   setup  = !render && task.messages.starts_with(SETUP);
            task.compile  = !render && !setup;
            if (begin != std::string::npos)
            {
                task.result = Message(task.messages[begin]);
                task.text   = task.messages.substr(begin + 1);
                return;
            }

            std::string stage = render ? "while being rendered" : setup ? "while Vulkan was initialized" : "while being compiled";
            task.result       = setup ? INTERNAL : FAILED;
            if (!task.killReason.empty())
            {
                task.text = task.killReason;
            }
            else if (WIFSIGNALED(status) && (WTERMSIG(status) == SIGKILL || WTERMSIG(status) == SIGTERM))
            {
                // By the user, or by the system because there is not enough memory. That can hit any process.
                task.result = INTERNAL;
                task.text   = "was killed " + stage + " (signal " + std::to_string(WTERMSIG(status)) + ")";
            }
            else if (WIFSIGNALED(status))
            {
                task.text = "crashed " + stage + " (signal " + std::to_string(WTERMSIG(status)) + ")";
            }
            else
            {
                task.text = "ended unexpectedly " + stage;
            }
        }

        size_t getMemoryLimit()
        {
            size_t limit    = size_t(1) << (sizeof(size_t) > 4 ? 32 : 30);
            size_t physical = size_t(sysconf(_SC_PHYS_PAGES)) * (sysconf(_SC_PAGESIZE) / 1024);
            return std::min(limit, physical / 2 * 1024);
        }

        size_t getUsedMemory(pid_t pid)
        {
            unsigned long pages = 0;
            if (FILE* file = std::fopen(("/proc/" + std::to_string(pid) + "/statm").c_str(), "re"))
            {
                if (std::fscanf(file, "%*u %lu", &pages) != 1)
                    pages = 0;
                std::fclose(file);
            }
            return size_t(pages) * sysconf(_SC_PAGESIZE);
        }

        void checkLimits(Task& task, const Options& options)
        {
            static const size_t memoryLimit = getMemoryLimit();
            if (!task.killReason.empty())
                return;
            if (Clock::now() >= task.deadline)
            {
                task.timeout    = true;
                task.killReason = "took longer than " + std::to_string(options.timeout) + (options.timeout == 1 ? " second" : " seconds");
            }
            else if (getUsedMemory(task.pid) > memoryLimit)
            {
                task.killReason = "used more than " + std::to_string(memoryLimit >> 20) + " MiB of memory";
            }
            if (!task.killReason.empty())
                killTask(task);
        }

        // Runs the tasks, not more than jobs at the same time. onDone is called whenever one of them is done.
        void run(const std::vector<Task*>& tasks, unsigned jobs, const Options& options, const std::function<void()>& onDone)
        {
            std::vector<Task*> running;
            size_t             next = 0;
            while (next < tasks.size() || !running.empty())
            {
                while (running.size() < jobs && next < tasks.size() && !receivedSignal)
                {
                    Task* pTask = tasks[next++];
                    start(*pTask, options.timeout);
                    if (!pTask->done)
                        running.push_back(pTask);
                    else
                        onDone();
                }

                // The end of the pipe usually means that the process has ended
                bool                       ended = false;
                std::vector<struct pollfd> pollFds;
                for (Task* pTask : running)
                {
                    ended |= !readMessages(*pTask);
                    pollFds.push_back({pTask->fd, POLLIN, 0});
                }
                if (ended)
                    poll(nullptr, 0, 1);
                else if (!receivedSignal)
                    poll(pollFds.data(), pollFds.size(), 50);

                if (receivedSignal)
                {
                    for (Task* pTask : running)
                    {
                        killTask(*pTask);
                    }
                    for (Task* pTask : running)
                    {
                        waitpid(pTask->pid, nullptr, 0);
                    }
                    handleSignals(SIG_DFL);
                    raise(receivedSignal);
                }

                for (size_t i = 0; i < running.size();)
                {
                    int status = 0;
                    if (waitpid(running[i]->pid, &status, WNOHANG) != running[i]->pid)
                    {
                        checkLimits(*running[i], options);
                        i++;
                        continue;
                    }
                    finish(*running[i], status);
                    running.erase(running.begin() + i);
                    onDone();
                }
            }
        }

        // Makes sure that the text is a single line of valid UTF-8. For file names all other bytes are kept.
        std::string cleanText(const std::string& text, bool isFileName)
        {
            std::string result;
            for (size_t i = 0; i < text.size();)
            {
                unsigned char byte = text[i];
                size_t length = byte < 0x80 ? 1 : byte >= 0xC2 && byte < 0xE0 ? 2 : (byte & 0xF0) == 0xE0 ? 3 : byte >= 0xF0 && byte < 0xF5 ? 4 : 0;

                bool isValid = length && i + length <= text.size();
                for (size_t j = 1; isValid && j < length; j++)
                {
                    isValid = (text[i + j] & 0xC0) == 0x80;
                }
                if (isValid && length > 2)
                {
                    // too long encodings, surrogates and characters that don't exist
                    unsigned char second = text[i + 1];
                    isValid              = !((byte == 0xE0 && second < 0xA0) || (byte == 0xED && second > 0x9F) || (byte == 0xF0 && second < 0x90)
                                || (byte == 0xF4 && second > 0x8F));
                }
                bool isControl = byte < 0x20 || byte == 0x7F || (isValid && byte == 0xC2 && (unsigned char) text[i + 1] < 0xA0);

                if (isControl)
                    result += isFileName ? '?' : ' ';
                else if (isValid)
                    result.append(text, i, length);
                else
                    result += isFileName ? char(byte) : '?';
                i += isValid ? length : 1;
            }
            return result;
        }

        std::string shorten(const std::string& text)
        {
            constexpr size_t maxLength = 500;
            if (text.size() <= maxLength)
                return text;
            size_t end = maxLength;
            while ((text[end] & 0xC0) == 0x80)
            {
                end--;
            }
            return text.substr(0, end) + "...";
        }

        const char* const usage = "Usage: vkbasalt-shader-check [--no-render] [--timeout SECONDS] [--include-path DIR] [--texture-path DIR] FILE...\n"
                                  "       vkbasalt-shader-check --help | --version\n";

        const char* const help =
            "\n"
            "Checks whether ReShade shaders (.fx) work with vkBasalt on this machine. They are compiled and rendered, without a window.\n"
            "\n"
            "  --no-render         only compile the shaders, without using the graphics driver\n"
            "  --timeout SECONDS   time limit for every shader, the default is 30\n"
            "  --include-path DIR  like reshadeIncludePath in the config file\n"
            "  --texture-path DIR  like reshadeTexturePath in the config file\n"
            "\n"
            "Writes one line for every file: FILE<TAB>ok<TAB> or FILE<TAB>failed<TAB>REASON\n"
            "Exit code: 0 if all files were checked, even if some failed, 1 if the check itself didn't work, 2 for wrong usage\n";

        [[noreturn]] void wrongUsage(const std::string& message)
        {
            std::fprintf(stderr, "vkbasalt-shader-check: %s\n%s", message.c_str(), usage);
            std::exit(2);
        }

        std::string checkDirectory(const std::string& option, const std::string& path)
        {
            // otherwise nearly all shaders would fail because of a typo
            std::error_code error;
            if (!std::filesystem::is_directory(path, error))
                wrongUsage("the directory for " + option + " doesn't exist: " + path);
            return path;
        }

        Options parseOptions(int argc, char** argv)
        {
            enum
            {
                NO_RENDER = 256,
                TIMEOUT,
                INCLUDE_PATH,
                TEXTURE_PATH,
                HELP,
                VERSION
            };
            const struct option longOptions[] = {
                {"no-render", no_argument, nullptr, NO_RENDER},
                {"timeout", required_argument, nullptr, TIMEOUT},
                {"include-path", required_argument, nullptr, INCLUDE_PATH},
                {"texture-path", required_argument, nullptr, TEXTURE_PATH},
                {"help", no_argument, nullptr, HELP},
                {"version", no_argument, nullptr, VERSION},
                {},
            };

            Options options;
            for (int option; (option = getopt_long(argc, argv, "", longOptions, nullptr)) != -1;)
            {
                switch (option)
                {
                    case NO_RENDER: options.render = false; break;
                    case TIMEOUT:
                    {
                        std::string value = optarg;
                        if (value.empty() || value.size() > 5 || value.find_first_not_of("0123456789") != std::string::npos || std::stoi(value) == 0)
                            wrongUsage("the timeout has to be a number of seconds between 1 and 99999");
                        options.timeout = std::stoi(value);
                        break;
                    }
                    case INCLUDE_PATH: options.includePath = checkDirectory("--include-path", optarg); break;
                    case TEXTURE_PATH: options.texturePath = checkDirectory("--texture-path", optarg); break;
                    case HELP: std::printf("%s%s", usage, help); std::exit(0);
                    case VERSION: std::printf("vkbasalt-shader-check %s\n", VKBASALT_VERSION); std::exit(0);
                    default: std::fputs(usage, stderr); std::exit(2);
                }
            }
            options.files.assign(argv + optind, argv + argc);
            if (options.files.empty())
                wrongUsage("there is no file to check");
            return options;
        }

        int checkShaders(const Options& options)
        {
            unsigned              jobs = std::max(1u, std::thread::hardware_concurrency());
            std::optional<size_t> deviceIndex;
            if (options.render)
            {
                Task probe;
                probe.function = probeDevice;
                run({&probe}, 1, options, [] {});
                if (probe.result == OK)
                {
                    size_t end  = 0;
                    deviceIndex = std::stoul(probe.text, &end);
                    jobs        = std::min(jobs, MAX_JOBS);
                    std::fprintf(stderr, "note: the shaders are rendered with %s\n", cleanText(probe.text.substr(end + 1), false).c_str());
                }
                else
                {
                    std::fprintf(stderr, "note: no Vulkan device found, the shaders were only compiled\n");
                }
            }

            std::vector<Task>  tasks(options.files.size());
            std::vector<Task*> pointers;
            for (size_t i = 0; i < tasks.size(); i++)
            {
                tasks[i].function = [&options, &file = options.files[i], deviceIndex](int fd) { checkShader(options, file, deviceIndex, fd); };
                pointers.push_back(&tasks[i]);
            }

            // Another shader can be the reason for a problem, e.g. all programs lose their device if the graphics card has to be reset.
            // So these are checked again, one after the other.
            bool repeat      = tasks.size() > 1 && jobs > 1;
            auto needsRepeat = [&repeat](const Task& task) {
                return repeat && (task.result == INTERNAL || task.timeout || (task.result == FAILED && !task.compile));
            };

            size_t printed  = 0;
            bool   internal = false;
            auto   print    = [&]() {
                for (; printed < tasks.size() && tasks[printed].done && !needsRepeat(tasks[printed]); printed++)
                {
                    const Task& task = tasks[printed];
                    std::string file = cleanText(options.files[printed], true);
                    std::string text = shorten(cleanText(task.text, false));
                    if (task.result == INTERNAL)
                    {
                        internal = true;
                        std::fprintf(stderr, "error: could not check %s: %s\n", file.c_str(), text.c_str());
                        continue;
                    }
                    std::printf("%s\t%s\t%s\n", file.c_str(), task.result == OK ? "ok" : "failed", text.c_str());
                    std::fflush(stdout);
                }
            };
            run(pointers, jobs, options, print);

            std::vector<Task*> repeated;
            for (Task& task : tasks)
            {
                if (needsRepeat(task))
                    repeated.push_back(&task);
            }
            repeat = false;
            for (Task* pTask : repeated)
            {
                pTask->done = false;
            }
            run(repeated, 1, options, print);
            print();

            if (std::ferror(stdout))
            {
                std::fprintf(stderr, "error: can't write the results\n");
                return 1;
            }
            return internal ? 1 : 0;
        }
    } // namespace
} // namespace vkBasalt

int main(int argc, char** argv)
{
    // an installed vkBasalt is loaded by every Vulkan program without this, and the config of the user must not change the result
    setenv("DISABLE_VKBASALT", "1", 1);
    setenv("VKBASALT_CONFIG_FILE", "/dev/null", 1);

    vkBasalt::Options options = vkBasalt::parseOptions(argc, argv);
    vkBasalt::handleSignals([](int signal) { vkBasalt::receivedSignal = signal; });
    // Writes nothing, but opens the log file. All child processes have to share it, otherwise each of them would start it again.
    vkBasalt::Logger::err("");
    try
    {
        return vkBasalt::checkShaders(options);
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
