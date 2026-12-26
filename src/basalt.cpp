#include "vulkan_include.hpp"

#include <mutex>
#include <map>
#include <vector>
#include <unordered_map>
#include <iostream>
#include <string>
#include <memory>
#include <cstring>

#include "util.hpp"
#include "keyboard_input.hpp"
#include "overlay_input_x11.hpp"

#include "logical_device.hpp"
#include "logical_swapchain.hpp"

#include "image_view.hpp"
#include "sampler.hpp"
#include "framebuffer.hpp"
#include "descriptor_set.hpp"
#include "shader.hpp"
#include "graphics_pipeline.hpp"
#include "command_buffer.hpp"
#include "buffer.hpp"
#include "config.hpp"
#include "fake_swapchain.hpp"
#include "renderpass.hpp"
#include "format.hpp"
#include "logger.hpp"

#include "effect.hpp"
#include "effect_fxaa.hpp"
#include "effect_cas.hpp"
#include "effect_dls.hpp"
#include "effect_smaa.hpp"
#include "effect_deband.hpp"
#include "effect_lut.hpp"
#include "effect_reshade.hpp"
#include "effect_transfer.hpp"
#include "effect_catalog.hpp"
#include "effect_settings.hpp"
#include "effect_state.hpp"
#include "overlay.hpp"

#define VKBASALT_NAME "VK_LAYER_VKBASALT_post_processing"

#if defined(__GNUC__) && __GNUC__ >= 4
#define VK_BASALT_EXPORT __attribute__((visibility("default")))
#else
#error "Unsupported platform!"
#endif

namespace vkBasalt
{
    std::shared_ptr<Config> pConfig = nullptr;

    Logger Logger::s_instance;

    // layer book-keeping information, to store dispatch tables by key
    std::unordered_map<void*, InstanceDispatch>                           instanceDispatchMap;
    std::unordered_map<void*, VkInstance>                                 instanceMap;
    std::unordered_map<void*, uint32_t>                                   instanceVersionMap;
    std::unordered_map<void*, std::shared_ptr<LogicalDevice>>             deviceMap;
    std::unordered_map<VkSwapchainKHR, std::shared_ptr<LogicalSwapchain>> swapchainMap;
    std::unordered_map<VkSurfaceKHR, uint32_t>                            surfaceWindowMap; // X11 windows

    // all available effects, needs the globalLock
    EffectCatalog& getEffectCatalog()
    {
        static EffectCatalog effectCatalog(*pConfig);
        return effectCatalog;
    }

    // which effects are turned on, needs the globalLock
    EffectState& getEffectState()
    {
        static EffectState effectState(pConfig->getOption<std::vector<std::string>>("effects", {"cas"}),
                                       pConfig->getOption<std::vector<std::string>>("disabledEffects"),
                                       pConfig->getOption<bool>("enableOnLaunch", true),
                                       getEffectCatalog().getNames());
        return effectState;
    }

    // The configured effects form a chain: they read the image set of their index and write to the next one.
    // The last set are the swapchain images if the effects can draw to them.
    std::vector<VkImage> getChainImages(LogicalSwapchain* pLogicalSwapchain, size_t set)
    {
        size_t begin = pLogicalSwapchain->imageCount * set;
        if (begin >= pLogicalSwapchain->fakeImages.size())
            return pLogicalSwapchain->images;

        auto it = pLogicalSwapchain->fakeImages.begin() + begin;
        return std::vector<VkImage>(it, it + pLogicalSwapchain->imageCount);
    }

    // Returns nullptr and sets the error to a message for the user if the effect can't be used
    std::shared_ptr<Effect> createEffect(LogicalDevice*              pLogicalDevice,
                                         LogicalSwapchain*           pLogicalSwapchain,
                                         const std::string&          name,
                                         const std::vector<VkImage>& firstImages,
                                         const std::vector<VkImage>& secondImages,
                                         std::string&                error)
    {
        VkFormat   format      = pLogicalSwapchain->format;
        VkFormat   unormFormat = convertToUNORM(format);
        VkFormat   srgbFormat  = convertToSRGB(format);
        VkExtent2D imageExtent = pLogicalSwapchain->imageExtent;

        Logger::debug("creating effect " + name);
        try
        {
            if (name == "fxaa")
                return std::make_shared<FxaaEffect>(pLogicalDevice, srgbFormat, imageExtent, firstImages, secondImages, pConfig.get());
            if (name == "cas")
                return std::make_shared<CasEffect>(pLogicalDevice, unormFormat, imageExtent, firstImages, secondImages, pConfig.get());
            if (name == "deband")
                return std::make_shared<DebandEffect>(pLogicalDevice, unormFormat, imageExtent, firstImages, secondImages, pConfig.get());
            if (name == "smaa")
                return std::make_shared<SmaaEffect>(pLogicalDevice, unormFormat, imageExtent, firstImages, secondImages, pConfig.get());
            if (name == "lut")
                return std::make_shared<LutEffect>(pLogicalDevice, unormFormat, imageExtent, firstImages, secondImages, pConfig.get());
            if (name == "dls")
                return std::make_shared<DlsEffect>(pLogicalDevice, unormFormat, imageExtent, firstImages, secondImages, pConfig.get());
            return std::make_shared<ReshadeEffect>(
                pLogicalDevice, format, imageExtent, firstImages, secondImages, pConfig.get(), name, getEffectCatalog().getShaderFile(name));
        }
        catch (const std::exception& e)
        {
            error = e.what();
            Logger::err("failed to create the effect " + name + ": " + error);
            return nullptr;
        }
    }

    // Creates the effect with this index of the EffectState or replaces it, the old one must not be in use
    void loadEffect(LogicalDevice* pLogicalDevice, LogicalSwapchain* pLogicalSwapchain, size_t index)
    {
        EffectState&       effectState = getEffectState();
        const std::string& name        = effectState.getName(index);
        bool               configured  = index < effectState.getConfiguredCount();

        std::string error;
        pLogicalSwapchain->effects[index].reset();
        std::shared_ptr<Effect> pEffect   = createEffect(pLogicalDevice,
                                                       pLogicalSwapchain,
                                                       name,
                                                       configured ? getChainImages(pLogicalSwapchain, index) : pLogicalSwapchain->scratchImages,
                                                       getChainImages(pLogicalSwapchain, configured ? index + 1 : effectState.getConfiguredCount()),
                                                       error);
        pLogicalSwapchain->effects[index] = pEffect;
        effectState.setError(index, error);

        // If a configured effect stops working because of a setting, it can be changed back
        std::vector<EffectSetting>& settings = pLogicalSwapchain->effectSettings[index];
        if (auto pReshadeEffect = std::dynamic_pointer_cast<ReshadeEffect>(pEffect))
            settings = pReshadeEffect->getSettings(getEffectCatalog().getPathOptions());
        else if (pEffect)
            settings = getBuiltinSettings(name);
        else if (!configured)
            settings.clear();
        pLogicalSwapchain->appliedSettings[index] = getSettingValues(settings, *pConfig);
    }

    // Returns an error message, it is empty if it worked
    std::string createScratchImages(LogicalDevice* pLogicalDevice, LogicalSwapchain* pLogicalSwapchain)
    {
        if (!pLogicalSwapchain->supportsExtraEffects)
            return "not supported by the driver";
        if (!pLogicalSwapchain->scratchImages.empty())
            return "";

        pLogicalSwapchain->scratchImages = createFakeSwapchainImages(
            pLogicalDevice, pLogicalSwapchain->swapchainCreateInfo, pLogicalSwapchain->imageCount, pLogicalSwapchain->scratchImageMemory);
        if (pLogicalSwapchain->scratchImages.empty())
            return "there is not enough graphics memory";

        pLogicalSwapchain->scratchTransfer =
            std::make_shared<TransferEffect>(pLogicalDevice,
                                             pLogicalSwapchain->format,
                                             pLogicalSwapchain->imageExtent,
                                             getChainImages(pLogicalSwapchain, getEffectState().getConfiguredCount()),
                                             pLogicalSwapchain->scratchImages,
                                             pConfig.get());
        return "";
    }

    // Loads the extra effects that were turned on. None of the extra effects may be in use.
    void loadExtraEffects(LogicalDevice* pLogicalDevice, LogicalSwapchain* pLogicalSwapchain)
    {
        EffectState& effectState = getEffectState();

        std::vector<size_t> missingEffects;
        for (size_t i = effectState.getConfiguredCount(); i < effectState.count(); i++)
        {
            if (effectState.isEnabled(i) && !pLogicalSwapchain->effects[i])
                missingEffects.push_back(i);
        }
        if (missingEffects.empty())
            return;

        // Effects stay loaded when they are turned off, so that the image can be compared quickly.
        // This is the time to get rid of them, otherwise trying all effects would need a lot of memory.
        for (size_t i = effectState.getConfiguredCount(); i < effectState.count(); i++)
        {
            if (!effectState.isEnabled(i))
            {
                pLogicalSwapchain->effects[i].reset();
                pLogicalSwapchain->effectSettings[i].clear();
                pLogicalSwapchain->appliedSettings[i].clear();
            }
        }

        std::string error = createScratchImages(pLogicalDevice, pLogicalSwapchain);
        for (size_t i : missingEffects)
        {
            if (error.empty())
                loadEffect(pLogicalDevice, pLogicalSwapchain, i);
            else
                effectState.setError(i, error);
        }
    }

    // The effects in the order in which they are applied, without the ones that are turned off or don't work
    std::vector<std::shared_ptr<Effect>> getEffectChain(LogicalSwapchain* pLogicalSwapchain)
    {
        EffectState& effectState = getEffectState();

        std::vector<std::shared_ptr<Effect>> effectChain = pLogicalSwapchain->bypasses;
        for (size_t i = 0; i < pLogicalSwapchain->effects.size(); i++)
        {
            const std::shared_ptr<Effect>& pEffect = pLogicalSwapchain->effects[i];
            if (!pEffect || !effectState.isEnabled(i))
                continue;

            if (i < effectState.getConfiguredCount())
            {
                effectChain[i] = pEffect;
            }
            else
            {
                effectChain.push_back(pLogicalSwapchain->scratchTransfer);
                effectChain.push_back(pEffect);
            }
        }
        if (pLogicalSwapchain->finalTransfer)
            effectChain.push_back(pLogicalSwapchain->finalTransfer);
        pLogicalSwapchain->effectRevision = effectState.getRevision();
        return effectChain;
    }

    // Applies the changes of the selection and the settings of the effects since the last time
    void updateEffectChain(LogicalDevice* pLogicalDevice, LogicalSwapchain* pLogicalSwapchain)
    {
        auto              start    = SettingsThrottle::Clock::now();
        SettingsThrottle& throttle = pLogicalSwapchain->settingsThrottle;

        std::vector<size_t> changedEffects;
        if (throttle.isDue(pConfig->getRevision(), start))
        {
            throttle.setApplied(pConfig->getRevision());
            for (size_t i = 0; i < pLogicalSwapchain->effectSettings.size(); i++)
            {
                std::vector<double> values = getSettingValues(pLogicalSwapchain->effectSettings[i], *pConfig);
                if (values != pLogicalSwapchain->appliedSettings[i])
                {
                    pLogicalSwapchain->appliedSettings[i] = values;
                    changedEffects.push_back(i);
                }
            }
        }

        if (changedEffects.empty() && pLogicalSwapchain->effectRevision == getEffectState().getRevision())
            return;

        // The old command buffers might still be in use. This only happens on user input, so waiting is fine.
        pLogicalDevice->vkd.QueueWaitIdle(pLogicalDevice->queue);
        pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device,
                                               pLogicalDevice->commandPool,
                                               pLogicalSwapchain->commandBuffersEffect.size(),
                                               pLogicalSwapchain->commandBuffersEffect.data());
        pLogicalSwapchain->commandBuffersEffect = allocateCommandBuffer(pLogicalDevice, pLogicalSwapchain->imageCount);

        for (size_t i : changedEffects)
        {
            if (!pLogicalSwapchain->effects[i] || !pLogicalSwapchain->effects[i]->reloadOptions())
                loadEffect(pLogicalDevice, pLogicalSwapchain, i);
        }
        auto end = SettingsThrottle::Clock::now();

        loadExtraEffects(pLogicalDevice, pLogicalSwapchain);

        bool hasDepth = pLogicalDevice->depthImageViews.size();
        writeCommandBuffers(pLogicalDevice,
                            getEffectChain(pLogicalSwapchain),
                            hasDepth ? pLogicalDevice->depthImages[0] : VK_NULL_HANDLE,
                            hasDepth ? pLogicalDevice->depthImageViews[0] : VK_NULL_HANDLE,
                            hasDepth ? pLogicalDevice->depthFormats[0] : VK_FORMAT_UNDEFINED,
                            pLogicalSwapchain->commandBuffersEffect);
        Logger::debug("wrote CommandBuffers after effects changed");

        if (!changedEffects.empty())
            throttle.setCost(end - start, end);
    }

    std::mutex globalLock;
#ifdef _GCC_
    using scoped_lock __attribute__((unused)) = std::lock_guard<std::mutex>;
#else
    using scoped_lock = std::lock_guard<std::mutex>;
#endif

    template<typename DispatchableType>
    void* GetKey(DispatchableType inst)
    {
        return *(void**) inst;
    }

    // The surface functions belong to extensions that may not be enabled, so they aren't part of the dispatch table.
    // They have to be queried in vkCreateInstance: later, older loaders (e.g. 1.3.204) return the start of the chain, which is this layer.
    std::unordered_map<void*, std::unordered_map<std::string, PFN_vkVoidFunction>> surfaceFunctionMap;

    template<typename FunctionType>
    FunctionType getNextInstanceFunction(VkInstance instance, const char* name)
    {
        return (FunctionType) surfaceFunctionMap[GetKey(instance)][name];
    }

    VkResult VKAPI_CALL vkBasalt_CreateInstance(const VkInstanceCreateInfo*  pCreateInfo,
                                                const VkAllocationCallbacks* pAllocator,
                                                VkInstance*                  pInstance)
    {
        VkLayerInstanceCreateInfo* layerCreateInfo = (VkLayerInstanceCreateInfo*) pCreateInfo->pNext;

        // step through the chain of pNext until we get to the link info
        while (layerCreateInfo
               && (layerCreateInfo->sType != VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO || layerCreateInfo->function != VK_LAYER_LINK_INFO))
        {
            layerCreateInfo = (VkLayerInstanceCreateInfo*) layerCreateInfo->pNext;
        }

        Logger::trace("vkCreateInstance");

        if (layerCreateInfo == nullptr)
        {
            // No loader instance create info
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        PFN_vkGetInstanceProcAddr gpa = layerCreateInfo->u.pLayerInfo->pfnNextGetInstanceProcAddr;
        // move chain on for next layer
        layerCreateInfo->u.pLayerInfo = layerCreateInfo->u.pLayerInfo->pNext;

        PFN_vkCreateInstance createFunc = (PFN_vkCreateInstance) gpa(VK_NULL_HANDLE, "vkCreateInstance");

        VkInstanceCreateInfo modifiedCreateInfo = *pCreateInfo;
        VkApplicationInfo    appInfo;
        if (modifiedCreateInfo.pApplicationInfo)
        {
            appInfo = *(modifiedCreateInfo.pApplicationInfo);
            if (appInfo.apiVersion < VK_API_VERSION_1_1)
            {
                appInfo.apiVersion = VK_API_VERSION_1_1;
            }
        }
        else
        {
            appInfo.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
            appInfo.pNext              = nullptr;
            appInfo.pApplicationName   = nullptr;
            appInfo.applicationVersion = 0;
            appInfo.pEngineName        = nullptr;
            appInfo.engineVersion      = 0;
            appInfo.apiVersion         = VK_API_VERSION_1_1;
        }

        modifiedCreateInfo.pApplicationInfo = &appInfo;
        VkResult ret                        = createFunc(&modifiedCreateInfo, pAllocator, pInstance);

        // fetch our own dispatch table for the functions we need, into the next layer
        InstanceDispatch dispatchTable;
        fillDispatchTableInstance(*pInstance, gpa, &dispatchTable);

        // store the table by key
        {
            scoped_lock l(globalLock);
            instanceDispatchMap[GetKey(*pInstance)] = dispatchTable;
            for (const char* name :
                 {"vkCreateXlibSurfaceKHR", "vkCreateXcbSurfaceKHR", "vkDestroySurfaceKHR", "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"})
                surfaceFunctionMap[GetKey(*pInstance)][name] = gpa(*pInstance, name);
            instanceMap[GetKey(*pInstance)]         = *pInstance;
            instanceVersionMap[GetKey(*pInstance)]  = modifiedCreateInfo.pApplicationInfo->apiVersion;
        }

        return ret;
    }

    void VKAPI_CALL vkBasalt_DestroyInstance(VkInstance instance, const VkAllocationCallbacks* pAllocator)
    {
        if (!instance)
            return;

        scoped_lock l(globalLock);

        Logger::trace("vkDestroyInstance");

        InstanceDispatch dispatchTable = instanceDispatchMap[GetKey(instance)];

        dispatchTable.DestroyInstance(instance, pAllocator);

        instanceDispatchMap.erase(GetKey(instance));
        surfaceFunctionMap.erase(GetKey(instance));
        instanceMap.erase(GetKey(instance));
        instanceVersionMap.erase(GetKey(instance));
    }

    // The create infos are opaque here, because the X11 headers conflict with the rest of the code
    using PFN_createX11Surface = VkResult(VKAPI_PTR*)(VkInstance, const void*, const VkAllocationCallbacks*, VkSurfaceKHR*);

    VkResult VKAPI_CALL vkBasalt_CreateXlibSurfaceKHR(VkInstance                   instance,
                                                      const void*                  pCreateInfo,
                                                      const VkAllocationCallbacks* pAllocator,
                                                      VkSurfaceKHR*                pSurface)
    {
        scoped_lock l(globalLock);
        Logger::trace("vkCreateXlibSurfaceKHR");

        VkResult result =
            getNextInstanceFunction<PFN_createX11Surface>(instance, "vkCreateXlibSurfaceKHR")(instance, pCreateInfo, pAllocator, pSurface);
        if (result == VK_SUCCESS)
            surfaceWindowMap[*pSurface] = getXlibSurfaceWindow(pCreateInfo);
        return result;
    }

    VkResult VKAPI_CALL vkBasalt_CreateXcbSurfaceKHR(VkInstance                   instance,
                                                     const void*                  pCreateInfo,
                                                     const VkAllocationCallbacks* pAllocator,
                                                     VkSurfaceKHR*                pSurface)
    {
        scoped_lock l(globalLock);
        Logger::trace("vkCreateXcbSurfaceKHR");

        VkResult result =
            getNextInstanceFunction<PFN_createX11Surface>(instance, "vkCreateXcbSurfaceKHR")(instance, pCreateInfo, pAllocator, pSurface);
        if (result == VK_SUCCESS)
            surfaceWindowMap[*pSurface] = getXcbSurfaceWindow(pCreateInfo);
        return result;
    }

    void VKAPI_CALL vkBasalt_DestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks* pAllocator)
    {
        scoped_lock l(globalLock);
        Logger::trace("vkDestroySurfaceKHR");

        surfaceWindowMap.erase(surface);
        getNextInstanceFunction<PFN_vkDestroySurfaceKHR>(instance, "vkDestroySurfaceKHR")(instance, surface, pAllocator);
    }

    VkResult VKAPI_CALL vkBasalt_CreateDevice(VkPhysicalDevice             physicalDevice,
                                              const VkDeviceCreateInfo*    pCreateInfo,
                                              const VkAllocationCallbacks* pAllocator,
                                              VkDevice*                    pDevice)
    {
        scoped_lock l(globalLock);
        Logger::trace("vkCreateDevice");
        VkLayerDeviceCreateInfo* layerCreateInfo = (VkLayerDeviceCreateInfo*) pCreateInfo->pNext;

        // step through the chain of pNext until we get to the link info
        while (layerCreateInfo
               && (layerCreateInfo->sType != VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO || layerCreateInfo->function != VK_LAYER_LINK_INFO))
        {
            layerCreateInfo = (VkLayerDeviceCreateInfo*) layerCreateInfo->pNext;
        }

        if (layerCreateInfo == nullptr)
        {
            // No loader instance create info
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        PFN_vkGetInstanceProcAddr gipa = layerCreateInfo->u.pLayerInfo->pfnNextGetInstanceProcAddr;
        PFN_vkGetDeviceProcAddr   gdpa = layerCreateInfo->u.pLayerInfo->pfnNextGetDeviceProcAddr;
        // move chain on for next layer
        layerCreateInfo->u.pLayerInfo = layerCreateInfo->u.pLayerInfo->pNext;

        PFN_vkCreateDevice createFunc = (PFN_vkCreateDevice) gipa(VK_NULL_HANDLE, "vkCreateDevice");

        // check and activate extentions
        uint32_t extensionCount = 0;

        instanceDispatchMap[GetKey(physicalDevice)].EnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extensionCount, nullptr);
        std::vector<VkExtensionProperties> extensionProperties(extensionCount);
        instanceDispatchMap[GetKey(physicalDevice)].EnumerateDeviceExtensionProperties(
            physicalDevice, nullptr, &extensionCount, extensionProperties.data());

        bool supportsMutableFormat = false;
        for (VkExtensionProperties properties : extensionProperties)
        {
            if (properties.extensionName == std::string("VK_KHR_swapchain_mutable_format"))
            {
                Logger::debug("device supports VK_KHR_swapchain_mutable_format");
                supportsMutableFormat = true;
                break;
            }
        }

        VkPhysicalDeviceProperties deviceProps;
        instanceDispatchMap[GetKey(physicalDevice)].GetPhysicalDeviceProperties(physicalDevice, &deviceProps);

        VkDeviceCreateInfo       modifiedCreateInfo = *pCreateInfo;
        std::vector<const char*> enabledExtensionNames;
        if (modifiedCreateInfo.enabledExtensionCount)
        {
            enabledExtensionNames = std::vector<const char*>(modifiedCreateInfo.ppEnabledExtensionNames,
                                                             modifiedCreateInfo.ppEnabledExtensionNames + modifiedCreateInfo.enabledExtensionCount);
        }

        if (supportsMutableFormat)
        {
            Logger::debug("activating mutable_format");
            addUniqueCString(enabledExtensionNames, "VK_KHR_swapchain_mutable_format");
        }
        if (deviceProps.apiVersion < VK_API_VERSION_1_2 || instanceVersionMap[GetKey(physicalDevice)] < VK_API_VERSION_1_2)
        {
            addUniqueCString(enabledExtensionNames, "VK_KHR_image_format_list");
        }
        modifiedCreateInfo.ppEnabledExtensionNames = enabledExtensionNames.data();
        modifiedCreateInfo.enabledExtensionCount   = enabledExtensionNames.size();

        // Active needed Features
        VkPhysicalDeviceFeatures deviceFeatures = {};
        if (modifiedCreateInfo.pEnabledFeatures)
        {
            deviceFeatures = *(modifiedCreateInfo.pEnabledFeatures);
        }
        deviceFeatures.shaderImageGatherExtended = VK_TRUE;
        modifiedCreateInfo.pEnabledFeatures      = &deviceFeatures;

        VkResult ret = createFunc(physicalDevice, &modifiedCreateInfo, pAllocator, pDevice);

        if (ret != VK_SUCCESS)
            return ret;

        std::shared_ptr<LogicalDevice> pLogicalDevice(new LogicalDevice());
        pLogicalDevice->vki                   = instanceDispatchMap[GetKey(physicalDevice)];
        pLogicalDevice->device                = *pDevice;
        pLogicalDevice->physicalDevice        = physicalDevice;
        pLogicalDevice->instance              = instanceMap[GetKey(physicalDevice)];
        pLogicalDevice->queue                 = VK_NULL_HANDLE;
        pLogicalDevice->queueFamilyIndex      = 0;
        pLogicalDevice->commandPool           = VK_NULL_HANDLE;
        pLogicalDevice->supportsMutableFormat = supportsMutableFormat;

        fillDispatchTableDevice(*pDevice, gdpa, &pLogicalDevice->vkd);

        uint32_t count;

        pLogicalDevice->vki.GetPhysicalDeviceQueueFamilyProperties(pLogicalDevice->physicalDevice, &count, nullptr);

        std::vector<VkQueueFamilyProperties> queueProperties(count);

        pLogicalDevice->vki.GetPhysicalDeviceQueueFamilyProperties(pLogicalDevice->physicalDevice, &count, queueProperties.data());
        for (uint32_t i = 0; i < pCreateInfo->queueCreateInfoCount; i++)
        {
            auto& queueInfo = pCreateInfo->pQueueCreateInfos[i];
            if ((queueProperties[queueInfo.queueFamilyIndex].queueFlags & VK_QUEUE_GRAPHICS_BIT))
            {
                pLogicalDevice->vkd.GetDeviceQueue(pLogicalDevice->device, queueInfo.queueFamilyIndex, 0, &pLogicalDevice->queue);

                VkCommandPoolCreateInfo commandPoolCreateInfo;
                commandPoolCreateInfo.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
                commandPoolCreateInfo.pNext            = nullptr;
                commandPoolCreateInfo.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; // for the overlay
                commandPoolCreateInfo.queueFamilyIndex = queueInfo.queueFamilyIndex;

                Logger::debug("Found graphics capable queue");
                pLogicalDevice->vkd.CreateCommandPool(pLogicalDevice->device, &commandPoolCreateInfo, nullptr, &pLogicalDevice->commandPool);
                pLogicalDevice->queueFamilyIndex = queueInfo.queueFamilyIndex;

                initializeDispatchTable(pLogicalDevice->queue, pLogicalDevice->device);

                break;
            }
        }

        if (!pLogicalDevice->queue)
            Logger::err("Did not find a graphics queue!");

        deviceMap[GetKey(*pDevice)] = pLogicalDevice;

        return VK_SUCCESS;
    }

    void VKAPI_CALL vkBasalt_DestroyDevice(VkDevice device, const VkAllocationCallbacks* pAllocator)
    {
        if (!device)
            return;

        scoped_lock l(globalLock);

        Logger::trace("vkDestroyDevice");

        LogicalDevice* pLogicalDevice = deviceMap[GetKey(device)].get();
        if (pLogicalDevice->commandPool != VK_NULL_HANDLE)
        {
            Logger::debug("DestroyCommandPool");
            pLogicalDevice->vkd.DestroyCommandPool(device, pLogicalDevice->commandPool, pAllocator);
        }

        pLogicalDevice->vkd.DestroyDevice(device, pAllocator);

        deviceMap.erase(GetKey(device));
    }

    bool supportsSurfaceUsage(LogicalDevice* pLogicalDevice, VkSurfaceKHR surface, VkImageUsageFlags usage)
    {
        auto getCapabilities = getNextInstanceFunction<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(pLogicalDevice->instance,
                                                                                                      "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");

        VkSurfaceCapabilitiesKHR capabilities;
        return getCapabilities && getCapabilities(pLogicalDevice->physicalDevice, surface, &capabilities) == VK_SUCCESS
               && (capabilities.supportedUsageFlags & usage) == usage;
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkBasalt_CreateSwapchainKHR(VkDevice                        device,
                                                               const VkSwapchainCreateInfoKHR* pCreateInfo,
                                                               const VkAllocationCallbacks*    pAllocator,
                                                               VkSwapchainKHR*                 pSwapchain)
    {
        scoped_lock l(globalLock);

        Logger::trace("vkCreateSwapchainKHR");

        LogicalDevice* pLogicalDevice = deviceMap[GetKey(device)].get();

        VkSwapchainCreateInfoKHR modifiedCreateInfo = *pCreateInfo;

        VkFormat format = modifiedCreateInfo.imageFormat;

        VkFormat srgbFormat  = isSRGB(format) ? format : convertToSRGB(format);
        VkFormat unormFormat = isSRGB(format) ? convertToUNORM(format) : format;
        Logger::debug(std::to_string(srgbFormat) + " " + std::to_string(unormFormat));

        VkFormat formats[] = {unormFormat, srgbFormat};

        // Extra effects need a copy of the image that the configured effects end in. Without mutable formats that is not a swapchain image.
        bool supportsExtraEffects = true;

        VkImageFormatListCreateInfoKHR imageFormatListCreateInfo;
        if (pLogicalDevice->supportsMutableFormat)
        {
            modifiedCreateInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                                            | VK_IMAGE_USAGE_SAMPLED_BIT; // we want to use the swapchain images as output of the graphics pipeline
            supportsExtraEffects = supportsSurfaceUsage(pLogicalDevice, modifiedCreateInfo.surface, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            if (supportsExtraEffects)
                modifiedCreateInfo.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            modifiedCreateInfo.flags |= VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR;
            // TODO what if the application already uses multiple formats for the swapchain?

            imageFormatListCreateInfo.sType           = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO_KHR;
            imageFormatListCreateInfo.pNext           = modifiedCreateInfo.pNext;
            imageFormatListCreateInfo.viewFormatCount = (srgbFormat == unormFormat) ? 1 : 2;
            imageFormatListCreateInfo.pViewFormats    = formats;

            modifiedCreateInfo.pNext = &imageFormatListCreateInfo;
        }

        // copies write to the swapchain images and the overlay is drawn on them
        modifiedCreateInfo.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

        Logger::debug("format " + std::to_string(modifiedCreateInfo.imageFormat));
        std::shared_ptr<LogicalSwapchain> pLogicalSwapchain(new LogicalSwapchain());
        pLogicalSwapchain->pLogicalDevice       = pLogicalDevice;
        pLogicalSwapchain->swapchainCreateInfo  = *pCreateInfo;
        pLogicalSwapchain->imageExtent          = modifiedCreateInfo.imageExtent;
        pLogicalSwapchain->format               = modifiedCreateInfo.imageFormat;
        pLogicalSwapchain->imageCount           = 0;
        pLogicalSwapchain->supportsExtraEffects = supportsExtraEffects;

        // still needed when images are created later
        if (pCreateInfo->imageSharingMode == VK_SHARING_MODE_CONCURRENT)
        {
            pLogicalSwapchain->queueFamilyIndices.assign(pCreateInfo->pQueueFamilyIndices,
                                                         pCreateInfo->pQueueFamilyIndices + pCreateInfo->queueFamilyIndexCount);
        }
        pLogicalSwapchain->swapchainCreateInfo.pQueueFamilyIndices = pLogicalSwapchain->queueFamilyIndices.data();

        VkResult result = pLogicalDevice->vkd.CreateSwapchainKHR(device, &modifiedCreateInfo, pAllocator, pSwapchain);

        swapchainMap[*pSwapchain] = pLogicalSwapchain;

        return result;
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkBasalt_GetSwapchainImagesKHR(VkDevice       device,
                                                                  VkSwapchainKHR swapchain,
                                                                  uint32_t*      pCount,
                                                                  VkImage*       pSwapchainImages)
    {
        scoped_lock l(globalLock);
        Logger::trace("vkGetSwapchainImagesKHR " + std::to_string(*pCount));

        LogicalDevice* pLogicalDevice = deviceMap[GetKey(device)].get();

        if (pSwapchainImages == nullptr)
        {
            return pLogicalDevice->vkd.GetSwapchainImagesKHR(device, swapchain, pCount, pSwapchainImages);
        }

        LogicalSwapchain* pLogicalSwapchain = swapchainMap[swapchain].get();

        // If the images got already requested once, return them again instead of creating new images
        if (pLogicalSwapchain->fakeImages.size())
        {
            *pCount = std::min<uint32_t>(*pCount, pLogicalSwapchain->imageCount);
            std::memcpy(pSwapchainImages, pLogicalSwapchain->fakeImages.data(), sizeof(VkImage) * (*pCount));
            return *pCount < pLogicalSwapchain->imageCount ? VK_INCOMPLETE : VK_SUCCESS;
        }

        pLogicalDevice->vkd.GetSwapchainImagesKHR(device, swapchain, &pLogicalSwapchain->imageCount, nullptr);
        pLogicalSwapchain->images.resize(pLogicalSwapchain->imageCount);
        pLogicalDevice->vkd.GetSwapchainImagesKHR(device, swapchain, &pLogicalSwapchain->imageCount, pLogicalSwapchain->images.data());

        // Not the effects option, because saving can add effects to it
        EffectState& effectState     = getEffectState();
        size_t       configuredCount = effectState.getConfiguredCount();

        // create 1 more set of images when we can't use the swapchain it self
        uint32_t fakeImageCount = pLogicalSwapchain->imageCount * (configuredCount + !pLogicalDevice->supportsMutableFormat);

        pLogicalSwapchain->fakeImages =
            createFakeSwapchainImages(pLogicalDevice, pLogicalSwapchain->swapchainCreateInfo, fakeImageCount, pLogicalSwapchain->fakeImageMemory);
        if (pLogicalSwapchain->fakeImages.empty())
        {
            Logger::err("there is not enough graphics memory for the images of the effects");
            pLogicalSwapchain->imageCount = 0;
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        Logger::debug("created fake swapchain images");

        pLogicalSwapchain->effects.resize(effectState.count());
        pLogicalSwapchain->effectSettings.resize(effectState.count());
        pLogicalSwapchain->appliedSettings.resize(effectState.count());

        auto createTransfer = [&](const std::vector<VkImage>& inputImages, const std::vector<VkImage>& outputImages) {
            return std::make_shared<TransferEffect>(
                pLogicalDevice, pLogicalSwapchain->format, pLogicalSwapchain->imageExtent, inputImages, outputImages, pConfig.get());
        };

        for (size_t i = 0; i < configuredCount; i++)
        {
            pLogicalSwapchain->bypasses.push_back(createTransfer(getChainImages(pLogicalSwapchain, i), getChainImages(pLogicalSwapchain, i + 1)));
            loadEffect(pLogicalDevice, pLogicalSwapchain, i);
        }
        if (!pLogicalDevice->supportsMutableFormat)
            pLogicalSwapchain->finalTransfer = createTransfer(getChainImages(pLogicalSwapchain, configuredCount), pLogicalSwapchain->images);

        // the ones that are already on stay on if the game creates a new swapchain
        loadExtraEffects(pLogicalDevice, pLogicalSwapchain);
        pLogicalSwapchain->settingsThrottle.setApplied(pConfig->getRevision());

        VkImageView depthImageView = pLogicalDevice->depthImageViews.size() ? pLogicalDevice->depthImageViews[0] : VK_NULL_HANDLE;
        VkImage     depthImage     = pLogicalDevice->depthImageViews.size() ? pLogicalDevice->depthImages[0] : VK_NULL_HANDLE;
        VkFormat    depthFormat    = pLogicalDevice->depthImageViews.size() ? pLogicalDevice->depthFormats[0] : VK_FORMAT_UNDEFINED;

        Logger::debug("effect count: " + std::to_string(configuredCount));

        pLogicalSwapchain->commandBuffersEffect = allocateCommandBuffer(pLogicalDevice, pLogicalSwapchain->imageCount);
        Logger::debug("allocated ComandBuffers " + std::to_string(pLogicalSwapchain->commandBuffersEffect.size()) + " for swapchain "
                      + convertToString(swapchain));

        writeCommandBuffers(
            pLogicalDevice, getEffectChain(pLogicalSwapchain), depthImage, depthImageView, depthFormat, pLogicalSwapchain->commandBuffersEffect);
        Logger::debug("wrote CommandBuffers");

        pLogicalSwapchain->semaphores = createSemaphores(pLogicalDevice, pLogicalSwapchain->imageCount);
        Logger::debug("created semaphores");
        for (unsigned int i = 0; i < pLogicalSwapchain->imageCount; i++)
        {
            Logger::debug(std::to_string(i) + " written commandbuffer " + convertToString(pLogicalSwapchain->commandBuffersEffect[i]));
        }
        Logger::trace("vkGetSwapchainImagesKHR");

        pLogicalSwapchain->defaultTransfer = createTransfer(getChainImages(pLogicalSwapchain, 0), pLogicalSwapchain->images);

        pLogicalSwapchain->commandBuffersNoEffect = allocateCommandBuffer(pLogicalDevice, pLogicalSwapchain->imageCount);

        writeCommandBuffers(pLogicalDevice,
                            {pLogicalSwapchain->defaultTransfer},
                            VK_NULL_HANDLE,
                            VK_NULL_HANDLE,
                            VK_FORMAT_UNDEFINED,
                            pLogicalSwapchain->commandBuffersNoEffect);

        for (unsigned int i = 0; i < pLogicalSwapchain->imageCount; i++)
        {
            Logger::debug(std::to_string(i) + " written commandbuffer " + convertToString(pLogicalSwapchain->commandBuffersNoEffect[i]));
        }

        *pCount = std::min<uint32_t>(*pCount, pLogicalSwapchain->imageCount);
        std::memcpy(pSwapchainImages, pLogicalSwapchain->fakeImages.data(), sizeof(VkImage) * (*pCount));
        return *pCount < pLogicalSwapchain->imageCount ? VK_INCOMPLETE : VK_SUCCESS;
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkBasalt_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* pPresentInfo)
    {
        scoped_lock l(globalLock);

        static KeyPress toggleKey(pConfig->getOption<std::string>("toggleKey", "Home"));
        static KeyPress overlayKey(pConfig->getOption<std::string>("overlayKey", "End"));
        static bool     showOverlay = false;

        EffectState& effectState = getEffectState();

        if (toggleKey.isNewPress())
            effectState.setActive(!effectState.isActive());

        bool overlayOpened = false;
        if (overlayKey.isNewPress())
        {
            showOverlay   = !showOverlay;
            overlayOpened = showOverlay;
        }

        LogicalDevice* pLogicalDevice = deviceMap[GetKey(queue)].get();

        std::vector<VkSemaphore> presentSemaphores;
        presentSemaphores.reserve(pPresentInfo->swapchainCount);

        // the first thing that reads the image is either an effect or a copy
        std::vector<VkPipelineStageFlags> waitStages(pPresentInfo->waitSemaphoreCount,
                                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);

        for (unsigned int i = 0; i < (*pPresentInfo).swapchainCount; i++)
        {
            uint32_t          index             = (*pPresentInfo).pImageIndices[i];
            VkSwapchainKHR    swapchain         = (*pPresentInfo).pSwapchains[i];
            LogicalSwapchain* pLogicalSwapchain = swapchainMap[swapchain].get();

            // Before the effects, so that changes are visible immediately
            VkCommandBuffer overlayCommandBuffer = VK_NULL_HANDLE;
            VkFence         overlayFence         = VK_NULL_HANDLE;
            if (showOverlay)
            {
                if (!pLogicalSwapchain->pOverlay)
                {
                    auto window = surfaceWindowMap.find(pLogicalSwapchain->swapchainCreateInfo.surface);

                    pLogicalSwapchain->pOverlay = std::make_unique<Overlay>(pLogicalDevice,
                                                                            pLogicalSwapchain->format,
                                                                            pLogicalSwapchain->imageExtent,
                                                                            pLogicalSwapchain->images,
                                                                            window != surfaceWindowMap.end() ? window->second : 0,
                                                                            pConfig->getOption<bool>("overlayBlockInput", true));
                }
                if (overlayOpened)
                    pLogicalSwapchain->pOverlay->show();
                overlayCommandBuffer =
                    pLogicalSwapchain->pOverlay->draw(index, effectState, pLogicalSwapchain->effectSettings, *pConfig, overlayFence);
            }
            else if (pLogicalSwapchain->pOverlay)
            {
                pLogicalSwapchain->pOverlay->hide();
            }

            updateEffectChain(pLogicalDevice, pLogicalSwapchain);

            for (size_t j = 0; j < pLogicalSwapchain->effects.size(); j++)
            {
                if (pLogicalSwapchain->effects[j] && (j < effectState.getConfiguredCount() || effectState.isEnabled(j)))
                    pLogicalSwapchain->effects[j]->updateEffect();
            }

            VkCommandBuffer commandBuffers[] = {
                effectState.shouldApply() ? pLogicalSwapchain->commandBuffersEffect[index] : pLogicalSwapchain->commandBuffersNoEffect[index],
                overlayCommandBuffer,
            };

            VkSubmitInfo submitInfo;
            submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            submitInfo.pNext              = nullptr;
            submitInfo.waitSemaphoreCount = i == 0 ? pPresentInfo->waitSemaphoreCount : 0;
            submitInfo.pWaitSemaphores    = i == 0 ? pPresentInfo->pWaitSemaphores : nullptr;
            submitInfo.pWaitDstStageMask  = i == 0 ? waitStages.data() : nullptr;
            submitInfo.commandBufferCount   = overlayCommandBuffer ? 2 : 1;
            submitInfo.pCommandBuffers      = commandBuffers;
            submitInfo.signalSemaphoreCount = 1;
            submitInfo.pSignalSemaphores    = &(pLogicalSwapchain->semaphores[index]);

            presentSemaphores.push_back(pLogicalSwapchain->semaphores[index]);

            VkResult vr = pLogicalDevice->vkd.QueueSubmit(pLogicalDevice->queue, 1, &submitInfo, overlayFence);

            if (vr != VK_SUCCESS)
            {
                return vr;
            }
        }

        VkPresentInfoKHR presentInfo   = *pPresentInfo;
        presentInfo.waitSemaphoreCount = presentSemaphores.size();
        presentInfo.pWaitSemaphores    = presentSemaphores.data();

        return pLogicalDevice->vkd.QueuePresentKHR(queue, &presentInfo);
    }

    VKAPI_ATTR void VKAPI_CALL vkBasalt_DestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks* pAllocator)
    {
        if (!swapchain)
            return;

        scoped_lock l(globalLock);
        // we need to delete the infos of the oldswapchain

        Logger::trace("vkDestroySwapchainKHR " + convertToString(swapchain));
        swapchainMap[swapchain]->destroy();
        swapchainMap.erase(swapchain);
        LogicalDevice* pLogicalDevice = deviceMap[GetKey(device)].get();

        pLogicalDevice->vkd.DestroySwapchainKHR(device, swapchain, pAllocator);
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkBasalt_CreateImage(VkDevice                     device,
                                                        const VkImageCreateInfo*     pCreateInfo,
                                                        const VkAllocationCallbacks* pAllocator,
                                                        VkImage*                     pImage)
    {
        scoped_lock l(globalLock);

        LogicalDevice* pLogicalDevice = deviceMap[GetKey(device)].get();
        if (isDepthFormat(pCreateInfo->format) && pCreateInfo->samples == VK_SAMPLE_COUNT_1_BIT
            && ((pCreateInfo->usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) == VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT))
        {
            Logger::debug("detected depth image with format: " + convertToString(pCreateInfo->format));
            Logger::debug(std::to_string(pCreateInfo->extent.width) + "x" + std::to_string(pCreateInfo->extent.height));
            Logger::debug(
                std::to_string((pCreateInfo->usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) == VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT));

            VkImageCreateInfo modifiedCreateInfo = *pCreateInfo;
            modifiedCreateInfo.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
            VkResult result = pLogicalDevice->vkd.CreateImage(device, &modifiedCreateInfo, pAllocator, pImage);
            pLogicalDevice->depthImages.push_back(*pImage);
            pLogicalDevice->depthFormats.push_back(pCreateInfo->format);

            return result;
        }
        else
        {
            return pLogicalDevice->vkd.CreateImage(device, pCreateInfo, pAllocator, pImage);
        }
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkBasalt_BindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize memoryOffset)
    {
        scoped_lock l(globalLock);

        LogicalDevice* pLogicalDevice = deviceMap[GetKey(device)].get();

        VkResult result = pLogicalDevice->vkd.BindImageMemory(device, image, memory, memoryOffset);
        // TODO what if the application creates more than one image before binding memory?
        if (pLogicalDevice->depthImages.size() && image == pLogicalDevice->depthImages.back())
        {
            Logger::debug("before creating depth image view");
            VkImageView depthImageView = createImageViews(pLogicalDevice,
                                                          pLogicalDevice->depthFormats[pLogicalDevice->depthImages.size() - 1],
                                                          {image},
                                                          VK_IMAGE_VIEW_TYPE_2D,
                                                          VK_IMAGE_ASPECT_DEPTH_BIT)[0];

            VkFormat depthFormat = pLogicalDevice->depthFormats[pLogicalDevice->depthImages.size() - 1];

            Logger::debug("created depth image view");
            pLogicalDevice->depthImageViews.push_back(depthImageView);
            if (pLogicalDevice->depthImageViews.size() > 1)
            {
                return result;
            }

            for (auto& it : swapchainMap)
            {
                LogicalSwapchain* pLogicalSwapchain = it.second.get();
                if (pLogicalSwapchain->pLogicalDevice == pLogicalDevice)
                {
                    if (pLogicalSwapchain->commandBuffersEffect.size())
                    {
                        pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device,
                                                               pLogicalDevice->commandPool,
                                                               pLogicalSwapchain->commandBuffersEffect.size(),
                                                               pLogicalSwapchain->commandBuffersEffect.data());
                        pLogicalSwapchain->commandBuffersEffect.clear();
                        pLogicalSwapchain->commandBuffersEffect = allocateCommandBuffer(pLogicalDevice, pLogicalSwapchain->imageCount);
                        Logger::debug("allocated CommandBuffers for swapchain " + convertToString(it.first));

                        writeCommandBuffers(pLogicalDevice,
                                            getEffectChain(pLogicalSwapchain),
                                            image,
                                            depthImageView,
                                            depthFormat,
                                            pLogicalSwapchain->commandBuffersEffect);
                        Logger::debug("wrote CommandBuffers");
                    }
                }
            }
        }
        return result;
    }

    VKAPI_ATTR void VKAPI_CALL vkBasalt_DestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks* pAllocator)
    {
        if (!image)
            return;

        scoped_lock l(globalLock);

        LogicalDevice* pLogicalDevice = deviceMap[GetKey(device)].get();

        for (uint32_t i = 0; i < pLogicalDevice->depthImages.size(); i++)
        {
            if (pLogicalDevice->depthImages[i] == image)
            {
                pLogicalDevice->depthImages.erase(pLogicalDevice->depthImages.begin() + i);
                // TODO what if a image gets destroyed before binding memory?
                if (pLogicalDevice->depthImageViews.size() - 1 >= i)
                {
                    pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, pLogicalDevice->depthImageViews[i], nullptr);
                    pLogicalDevice->depthImageViews.erase(pLogicalDevice->depthImageViews.begin() + i);
                }
                pLogicalDevice->depthFormats.erase(pLogicalDevice->depthFormats.begin() + i);

                VkImageView depthImageView = pLogicalDevice->depthImageViews.size() ? pLogicalDevice->depthImageViews[0] : VK_NULL_HANDLE;
                VkImage     depthImage     = pLogicalDevice->depthImageViews.size() ? pLogicalDevice->depthImages[0] : VK_NULL_HANDLE;
                VkFormat    depthFormat    = pLogicalDevice->depthImageViews.size() ? pLogicalDevice->depthFormats[0] : VK_FORMAT_UNDEFINED;
                for (auto& it : swapchainMap)
                {
                    LogicalSwapchain* pLogicalSwapchain = it.second.get();
                    if (pLogicalSwapchain->pLogicalDevice == pLogicalDevice)
                    {
                        if (pLogicalSwapchain->commandBuffersEffect.size())
                        {
                            pLogicalDevice->vkd.FreeCommandBuffers(pLogicalDevice->device,
                                                                   pLogicalDevice->commandPool,
                                                                   pLogicalSwapchain->commandBuffersEffect.size(),
                                                                   pLogicalSwapchain->commandBuffersEffect.data());
                            pLogicalSwapchain->commandBuffersEffect.clear();
                            pLogicalSwapchain->commandBuffersEffect = allocateCommandBuffer(pLogicalDevice, pLogicalSwapchain->imageCount);
                            Logger::debug("allocated CommandBuffers for swapchain " + convertToString(it.first));

                            writeCommandBuffers(pLogicalDevice,
                                                getEffectChain(pLogicalSwapchain),
                                                depthImage,
                                                depthImageView,
                                                depthFormat,
                                                pLogicalSwapchain->commandBuffersEffect);
                            Logger::debug("wrote CommandBuffers");
                        }
                    }
                }
            }
        }

        pLogicalDevice->vkd.DestroyImage(pLogicalDevice->device, image, pAllocator);
    }

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Enumeration function

    VkResult VKAPI_CALL vkBasalt_EnumerateInstanceLayerProperties(uint32_t* pPropertyCount, VkLayerProperties* pProperties)
    {
        if (pPropertyCount)
            *pPropertyCount = 1;

        if (pProperties)
        {
            std::strcpy(pProperties->layerName, VKBASALT_NAME);
            std::strcpy(pProperties->description, "a post processing layer");
            pProperties->implementationVersion = 1;
            pProperties->specVersion           = VK_MAKE_VERSION(1, 2, 0);
        }

        return VK_SUCCESS;
    }

    VkResult VKAPI_CALL vkBasalt_EnumerateDeviceLayerProperties(VkPhysicalDevice   physicalDevice,
                                                                uint32_t*          pPropertyCount,
                                                                VkLayerProperties* pProperties)
    {
        return vkBasalt_EnumerateInstanceLayerProperties(pPropertyCount, pProperties);
    }

    VkResult VKAPI_CALL vkBasalt_EnumerateInstanceExtensionProperties(const char*            pLayerName,
                                                                      uint32_t*              pPropertyCount,
                                                                      VkExtensionProperties* pProperties)
    {
        if (pLayerName == NULL || std::strcmp(pLayerName, VKBASALT_NAME))
        {
            return VK_ERROR_LAYER_NOT_PRESENT;
        }

        // don't expose any extensions
        if (pPropertyCount)
        {
            *pPropertyCount = 0;
        }
        return VK_SUCCESS;
    }

    VkResult VKAPI_CALL vkBasalt_EnumerateDeviceExtensionProperties(VkPhysicalDevice       physicalDevice,
                                                                    const char*            pLayerName,
                                                                    uint32_t*              pPropertyCount,
                                                                    VkExtensionProperties* pProperties)
    {
        // pass through any queries that aren't to us
        if (pLayerName == NULL || std::strcmp(pLayerName, VKBASALT_NAME))
        {
            if (physicalDevice == VK_NULL_HANDLE)
            {
                return VK_SUCCESS;
            }

            scoped_lock l(globalLock);
            return instanceDispatchMap[GetKey(physicalDevice)].EnumerateDeviceExtensionProperties(
                physicalDevice, pLayerName, pPropertyCount, pProperties);
        }

        // don't expose any extensions
        if (pPropertyCount)
        {
            *pPropertyCount = 0;
        }
        return VK_SUCCESS;
    }
} // namespace vkBasalt

extern "C"
{ // these are the entry points for the layer, so they need to be c-linkeable

    VK_BASALT_EXPORT PFN_vkVoidFunction VKAPI_CALL vkBasalt_GetDeviceProcAddr(VkDevice device, const char* pName);
    VK_BASALT_EXPORT PFN_vkVoidFunction VKAPI_CALL vkBasalt_GetInstanceProcAddr(VkInstance instance, const char* pName);

#define GETPROCADDR(func) \
    if (!std::strcmp(pName, "vk" #func)) \
        return (PFN_vkVoidFunction) &vkBasalt::vkBasalt_##func;
    /*
    Return our funktions for the funktions we want to intercept
    the macro takes the name and returns our vkBasalt_##func, if the name is equal
    */

    // vkGetDeviceProcAddr needs to behave like vkGetInstanceProcAddr thanks to some games
#define INTERCEPT_CALLS \
    /* instance chain functions we intercept */ \
    if (!std::strcmp(pName, "vkGetInstanceProcAddr")) \
        return (PFN_vkVoidFunction) &vkBasalt_GetInstanceProcAddr; \
    GETPROCADDR(EnumerateInstanceLayerProperties); \
    GETPROCADDR(EnumerateInstanceExtensionProperties); \
    GETPROCADDR(CreateInstance); \
    GETPROCADDR(DestroyInstance); \
\
    /* device chain functions we intercept*/ \
    if (!std::strcmp(pName, "vkGetDeviceProcAddr")) \
        return (PFN_vkVoidFunction) &vkBasalt_GetDeviceProcAddr; \
    GETPROCADDR(EnumerateDeviceLayerProperties); \
    GETPROCADDR(EnumerateDeviceExtensionProperties); \
    GETPROCADDR(CreateDevice); \
    GETPROCADDR(DestroyDevice); \
    GETPROCADDR(CreateSwapchainKHR); \
    GETPROCADDR(GetSwapchainImagesKHR); \
    GETPROCADDR(QueuePresentKHR); \
    GETPROCADDR(DestroySwapchainKHR); \
\
    if (vkBasalt::pConfig->getOption<std::string>("depthCapture", "off") == "on") \
    { \
        GETPROCADDR(CreateImage); \
        GETPROCADDR(DestroyImage); \
        GETPROCADDR(BindImageMemory); \
    }

    VK_BASALT_EXPORT PFN_vkVoidFunction VKAPI_CALL vkBasalt_GetDeviceProcAddr(VkDevice device, const char* pName)
    {
        if (vkBasalt::pConfig == nullptr)
        {
            vkBasalt::pConfig = std::shared_ptr<vkBasalt::Config>(new vkBasalt::Config());
        }

        INTERCEPT_CALLS

        {
            vkBasalt::scoped_lock l(vkBasalt::globalLock);
            return vkBasalt::deviceMap[vkBasalt::GetKey(device)]->vkd.GetDeviceProcAddr(device, pName);
        }
    }

    VK_BASALT_EXPORT PFN_vkVoidFunction VKAPI_CALL vkBasalt_GetInstanceProcAddr(VkInstance instance, const char* pName)
    {
        if (vkBasalt::pConfig == nullptr)
        {
            vkBasalt::pConfig = std::shared_ptr<vkBasalt::Config>(new vkBasalt::Config());
        }

        INTERCEPT_CALLS

        {
            vkBasalt::scoped_lock l(vkBasalt::globalLock);
            PFN_vkVoidFunction next = vkBasalt::instanceDispatchMap[vkBasalt::GetKey(instance)].GetInstanceProcAddr(instance, pName);

            // only expose the functions of the surface extensions if they are available
            if (next)
            {
                GETPROCADDR(CreateXlibSurfaceKHR);
                GETPROCADDR(CreateXcbSurfaceKHR);
                GETPROCADDR(DestroySurfaceKHR);
            }
            return next;
        }
    }

} // extern "C"
