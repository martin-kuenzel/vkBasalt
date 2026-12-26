#include "vulkan_include.hpp"

#include <mutex>
#include <map>
#include <vector>
#include <unordered_map>
#include <iostream>
#include <string>
#include <memory>
#include <cstdlib>
#include <cstring>
#include <algorithm>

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
#include "notifier.hpp"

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
    Logger Logger::s_instance;

    // layer book-keeping information, to store dispatch tables by key
    std::unordered_map<void*, InstanceDispatch>                           instanceDispatchMap;
    std::unordered_map<void*, VkInstance>                                 instanceMap;
    std::unordered_map<void*, uint32_t>                                   instanceVersionMap;
    std::unordered_map<void*, std::shared_ptr<LogicalDevice>>             deviceMap;
    std::unordered_map<VkSurfaceKHR, uint32_t>                            surfaceWindowMap; // X11 windows
    // Never destroyed, because the effects can't be destroyed anymore if the application exits without destroying its swapchains
    auto& swapchainMap = *new std::unordered_map<VkSwapchainKHR, std::shared_ptr<LogicalSwapchain>>();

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

    // The configuration is loaded once when it is needed for the first time.
    // Returns nullptr if that failed, in which case the layer has to stay passive.
    Config* getConfig() noexcept
    {
        static const std::unique_ptr<Config> config = []() noexcept {
            std::unique_ptr<Config> newConfig;
            try
            {
                newConfig = std::make_unique<Config>();
            }
            catch (const std::exception& e)
            {
                reportProblem(std::string("The vkBasalt configuration could not be loaded, no effects are applied: ") + e.what());
            }
            return newConfig;
        }();
        return config.get();
    }

    // Whether vkBasalt should do anything in this process. If not, everything is passed on unmodified.
    bool isActivated() noexcept
    {
        static const bool activated = []() noexcept {
            try
            {
                Config* pConfig = getConfig();
                if (!pConfig)
                {
                    return false;
                }
                const bool  autoActivate = pConfig->getOption<bool>("autoActivate", true);
                const char* enable       = std::getenv("ENABLE_VKBASALT");
                if (autoActivate || (enable && !std::strcmp(enable, "1")))
                {
                    return true;
                }
                Logger::info("vkBasalt is inactive because autoActivate is false in the config file and ENABLE_VKBASALT=1 is not set");
            }
            catch (...)
            {
            }
            return false;
        }();
        return activated;
    }

    bool isDepthCaptureEnabled() noexcept
    {
        static const bool enabled = []() noexcept {
            try
            {
                Config* pConfig = getConfig();
                return pConfig && pConfig->getOption<std::string>("depthCapture", "off") == "on";
            }
            catch (...)
            {
                return false;
            }
        }();
        return enabled;
    }

    // Exceptions must not leave the layer. To be called in a catch block, returns the error for the application.
    VkResult handleException(const char* function) noexcept
    {
        VkResult result = VK_ERROR_OUT_OF_HOST_MEMORY;
        try
        {
            try
            {
                throw;
            }
            catch (const VulkanError& e)
            {
                result = e.result;
                Logger::err(std::string(function) + ": " + e.what());
            }
            catch (const std::exception& e)
            {
                Logger::err(std::string(function) + ": " + e.what());
            }
        }
        catch (...)
        {
        }
        return result;
    }

    // globalLock has to be held, returns nullptr for unknown objects
    template<typename DispatchableType>
    std::shared_ptr<LogicalDevice> findLogicalDevice(DispatchableType object)
    {
        if (!object)
        {
            return nullptr;
        }
        auto found = deviceMap.find(GetKey(object));
        return found != deviceMap.end() ? found->second : nullptr;
    }

    template<typename DispatchableType>
    std::shared_ptr<LogicalDevice> getLogicalDevice(DispatchableType object)
    {
        scoped_lock l(globalLock);
        return findLogicalDevice(object);
    }

    // globalLock has to be held, returns nullptr if there are no effects for the swapchain
    LogicalSwapchain* findActiveSwapchain(const LogicalDevice* pLogicalDevice, VkSwapchainKHR swapchain)
    {
        auto found = swapchainMap.find(swapchain);
        if (found == swapchainMap.end() || found->second->pLogicalDevice != pLogicalDevice || found->second->passThrough)
        {
            return nullptr;
        }
        return found->second.get();
    }

    // all available effects, needs the globalLock
    EffectCatalog& getEffectCatalog()
    {
        static EffectCatalog effectCatalog(*getConfig());
        return effectCatalog;
    }

    // which effects are turned on, needs the globalLock
    EffectState& getEffectState()
    {
        static EffectState effectState = []() {
            Config* pConfig = getConfig();

            std::vector<std::string> names = pConfig->getOption<std::vector<std::string>>("effects", {"cas"});
            std::erase(names, "");
            return EffectState(names,
                               pConfig->getOption<std::vector<std::string>>("disabledEffects"),
                               pConfig->getOption<bool>("enableOnLaunch", true),
                               getEffectCatalog().getNames());
        }();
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
        Config*    pConfig     = getConfig();

        Logger::debug("creating effect " + name);
        try
        {
            if (name == "fxaa")
                return std::make_shared<FxaaEffect>(pLogicalDevice, srgbFormat, imageExtent, firstImages, secondImages, pConfig);
            if (name == "cas")
                return std::make_shared<CasEffect>(pLogicalDevice, unormFormat, imageExtent, firstImages, secondImages, pConfig);
            if (name == "deband")
                return std::make_shared<DebandEffect>(pLogicalDevice, unormFormat, imageExtent, firstImages, secondImages, pConfig);
            if (name == "smaa")
                return std::make_shared<SmaaEffect>(pLogicalDevice, unormFormat, imageExtent, firstImages, secondImages, pConfig);
            if (name == "lut")
                return std::make_shared<LutEffect>(pLogicalDevice, unormFormat, imageExtent, firstImages, secondImages, pConfig);
            if (name == "dls")
                return std::make_shared<DlsEffect>(pLogicalDevice, unormFormat, imageExtent, firstImages, secondImages, pConfig);
            return std::make_shared<ReshadeEffect>(
                pLogicalDevice, format, imageExtent, firstImages, secondImages, pConfig, name, getEffectCatalog().getShaderFile(name));
        }
        catch (const std::exception& e)
        {
            error = e.what();
            return nullptr;
        }
    }

    // Creates the effect with this index of the EffectState or replaces it, the old one must not be in use
    // starting is false if the user is in the overlay, which shows the error
    void loadEffect(LogicalDevice* pLogicalDevice, LogicalSwapchain* pLogicalSwapchain, size_t index, bool starting = false)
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
        if (!error.empty())
        {
            std::string message = "The effect \"" + name + "\" could not be loaded and is skipped: " + error;
            // not again for every new swapchain
            if (starting && configured && effectState.isEnabled(index) && effectState.getError(index).empty())
                reportProblem(message);
            else
                Logger::err(message);
        }
        effectState.setError(index, error);

        // If a configured effect stops working because of a setting, it can be changed back
        std::vector<EffectSetting>& settings = pLogicalSwapchain->effectSettings[index];
        if (auto pReshadeEffect = std::dynamic_pointer_cast<ReshadeEffect>(pEffect))
            settings = pReshadeEffect->getSettings(getEffectCatalog().getPathOptions());
        else if (pEffect)
            settings = getBuiltinSettings(name);
        else if (!configured)
            settings.clear();
        pLogicalSwapchain->appliedSettings[index] = getSettingValues(settings, *getConfig());
    }

    // Returns an error message, it is empty if it worked
    std::string createScratchImages(LogicalDevice* pLogicalDevice, LogicalSwapchain* pLogicalSwapchain)
    {
        if (!pLogicalSwapchain->supportsExtraEffects)
            return "not supported by the driver";
        if (pLogicalSwapchain->scratchTransfer)
            return "";

        if (pLogicalSwapchain->scratchImages.empty())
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
                                             getConfig());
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

    // Returns the index of the depth image that is used by the effects or depthImages.size() if there is none
    size_t findUsedDepthImage(const LogicalDevice* pLogicalDevice)
    {
        size_t i = 0;
        while (i < pLogicalDevice->depthImages.size() && !pLogicalDevice->depthImageViews[i])
        {
            i++;
        }
        return i;
    }

    void createEffectCommandBuffers(LogicalSwapchain* pLogicalSwapchain)
    {
        LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;

        const size_t i              = findUsedDepthImage(pLogicalDevice);
        const bool   hasDepth       = i < pLogicalDevice->depthImages.size();
        VkImageView  depthImageView = hasDepth ? pLogicalDevice->depthImageViews[i] : VK_NULL_HANDLE;
        VkImage      depthImage     = hasDepth ? pLogicalDevice->depthImages[i] : VK_NULL_HANDLE;
        VkFormat     depthFormat    = hasDepth ? pLogicalDevice->depthFormats[i] : VK_FORMAT_UNDEFINED;

        // first, because this also sets the revision: it should not be tried again for every frame if the rest fails
        std::vector<std::shared_ptr<Effect>> effectChain = getEffectChain(pLogicalSwapchain);

        pLogicalSwapchain->commandBuffersEffect = allocateCommandBuffer(pLogicalDevice, pLogicalSwapchain->imageCount);
        Logger::debug("allocated ComandBuffers " + std::to_string(pLogicalSwapchain->commandBuffersEffect.size()));

        writeCommandBuffers(pLogicalDevice, effectChain, depthImage, depthImageView, depthFormat, pLogicalSwapchain->commandBuffersEffect);
        Logger::debug("wrote CommandBuffers");
    }

    // Creates the command buffers with the effects again, the old ones must not be in use.
    // There are none if that fails, the images are presented without effects in this case.
    void updateEffectCommandBuffers(LogicalSwapchain* pLogicalSwapchain) noexcept
    {
        freeCommandBuffers(pLogicalSwapchain->pLogicalDevice, pLogicalSwapchain->commandBuffersEffect);
        try
        {
            createEffectCommandBuffers(pLogicalSwapchain);
        }
        catch (const std::exception& e)
        {
            freeCommandBuffers(pLogicalSwapchain->pLogicalDevice, pLogicalSwapchain->commandBuffersEffect);
            reportProblem(std::string("The effects are turned off, because they could not be updated: ") + e.what());
        }
    }

    // Applies the changes of the selection and the settings of the effects since the last time
    void updateEffectChain(LogicalDevice* pLogicalDevice, LogicalSwapchain* pLogicalSwapchain)
    {
        Config*           pConfig  = getConfig();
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
        VkResult result = pLogicalDevice->vkd.QueueWaitIdle(pLogicalDevice->queue);
        ASSERT_VULKAN(result);
        freeCommandBuffers(pLogicalDevice, pLogicalSwapchain->commandBuffersEffect);

        for (size_t i : changedEffects)
        {
            if (!pLogicalSwapchain->effects[i] || !pLogicalSwapchain->effects[i]->reloadOptions())
                loadEffect(pLogicalDevice, pLogicalSwapchain, i);
        }
        auto end = SettingsThrottle::Clock::now();

        loadExtraEffects(pLogicalDevice, pLogicalSwapchain);

        updateEffectCommandBuffers(pLogicalSwapchain);

        if (!changedEffects.empty())
            throttle.setCost(end - start, end);
    }

    // The surface functions belong to extensions that may not be enabled, so they aren't part of the dispatch table.
    // They have to be queried in vkCreateInstance: later, older loaders (e.g. 1.3.204) return the start of the chain, which is this layer.
    std::unordered_map<void*, std::unordered_map<std::string, PFN_vkVoidFunction>> surfaceFunctionMap;

    // globalLock has to be held, returns nullptr if the function isn't available
    template<typename FunctionType>
    FunctionType findNextInstanceFunction(VkInstance instance, const char* name)
    {
        auto functions = surfaceFunctionMap.find(GetKey(instance));
        if (functions == surfaceFunctionMap.end())
        {
            return nullptr;
        }
        auto found = functions->second.find(name);
        return found != functions->second.end() ? (FunctionType) found->second : nullptr;
    }

    VkResult VKAPI_CALL vkBasalt_CreateInstance(const VkInstanceCreateInfo*  pCreateInfo,
                                                const VkAllocationCallbacks* pAllocator,
                                                VkInstance*                  pInstance)
    try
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

        PFN_vkGetInstanceProcAddr gpa       = layerCreateInfo->u.pLayerInfo->pfnNextGetInstanceProcAddr;
        VkLayerInstanceLink*      nextLayer = layerCreateInfo->u.pLayerInfo->pNext;

        PFN_vkCreateInstance createFunc = (PFN_vkCreateInstance) gpa(VK_NULL_HANDLE, "vkCreateInstance");
        if (!createFunc)
        {
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        // an apiVersion of 0 is the same as 1.0
        const uint32_t appApiVersion = pCreateInfo->pApplicationInfo && pCreateInfo->pApplicationInfo->apiVersion
                                           ? pCreateInfo->pApplicationInfo->apiVersion
                                           : VK_API_VERSION_1_0;
        uint32_t       apiVersion    = isActivated() ? std::max<uint32_t>(appApiVersion, VK_API_VERSION_1_1) : appApiVersion;

        VkInstanceCreateInfo modifiedCreateInfo = *pCreateInfo;
        VkApplicationInfo    appInfo;
        if (modifiedCreateInfo.pApplicationInfo)
        {
            appInfo = *(modifiedCreateInfo.pApplicationInfo);
        }
        else
        {
            appInfo.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
            appInfo.pNext              = nullptr;
            appInfo.pApplicationName   = nullptr;
            appInfo.applicationVersion = 0;
            appInfo.pEngineName        = nullptr;
            appInfo.engineVersion      = 0;
        }
        appInfo.apiVersion                  = apiVersion;
        modifiedCreateInfo.pApplicationInfo = &appInfo;

        // move chain on for next layer
        layerCreateInfo->u.pLayerInfo = nextLayer;
        VkResult ret                  = createFunc(isActivated() ? &modifiedCreateInfo : pCreateInfo, pAllocator, pInstance);

        if (ret != VK_SUCCESS && apiVersion != appApiVersion)
        {
            Logger::info("could not create a Vulkan 1.1 instance, trying again without changes: " + vkResultToString(ret));
            apiVersion = appApiVersion;
            // the next layer has already moved the chain on
            layerCreateInfo->u.pLayerInfo = nextLayer;
            ret                           = createFunc(pCreateInfo, pAllocator, pInstance);
        }

        if (ret != VK_SUCCESS)
        {
            return ret;
        }

        // fetch our own dispatch table for the functions we need, into the next layer
        InstanceDispatch dispatchTable;
        fillDispatchTableInstance(*pInstance, gpa, &dispatchTable);

        // store the table by key
        try
        {
            scoped_lock l(globalLock);
            instanceDispatchMap[GetKey(*pInstance)] = dispatchTable;
            if (isActivated())
            {
                for (const char* name :
                     {"vkCreateXlibSurfaceKHR", "vkCreateXcbSurfaceKHR", "vkDestroySurfaceKHR", "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"})
                    surfaceFunctionMap[GetKey(*pInstance)][name] = gpa(*pInstance, name);
            }
            instanceMap[GetKey(*pInstance)]         = *pInstance;
            instanceVersionMap[GetKey(*pInstance)]  = apiVersion;
        }
        catch (...)
        {
            dispatchTable.DestroyInstance(*pInstance, pAllocator);
            throw;
        }

        return ret;
    }
    catch (...)
    {
        return handleException("vkCreateInstance");
    }

    void VKAPI_CALL vkBasalt_DestroyInstance(VkInstance instance, const VkAllocationCallbacks* pAllocator)
    {
        if (!instance)
            return;

        PFN_vkDestroyInstance destroyFunc = nullptr;
        {
            scoped_lock l(globalLock);

            Logger::trace("vkDestroyInstance");

            if (auto found = instanceDispatchMap.find(GetKey(instance)); found != instanceDispatchMap.end())
            {
                destroyFunc = found->second.DestroyInstance;
            }

            instanceDispatchMap.erase(GetKey(instance));
            surfaceFunctionMap.erase(GetKey(instance));
            instanceMap.erase(GetKey(instance));
            instanceVersionMap.erase(GetKey(instance));
        }

        if (destroyFunc)
        {
            destroyFunc(instance, pAllocator);
        }
    }

    // The create infos are opaque here, because the X11 headers conflict with the rest of the code
    using PFN_createX11Surface = VkResult(VKAPI_PTR*)(VkInstance, const void*, const VkAllocationCallbacks*, VkSurfaceKHR*);

    VkResult createX11Surface(const char*                  function,
                              uint32_t                     (*getWindow)(const void*),
                              VkInstance                   instance,
                              const void*                  pCreateInfo,
                              const VkAllocationCallbacks* pAllocator,
                              VkSurfaceKHR*                pSurface)
    {
        PFN_createX11Surface createFunc;
        {
            scoped_lock l(globalLock);
            Logger::trace(function);
            createFunc = findNextInstanceFunction<PFN_createX11Surface>(instance, function);
        }
        if (!createFunc)
        {
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        VkResult result = createFunc(instance, pCreateInfo, pAllocator, pSurface);
        if (result == VK_SUCCESS)
        {
            try
            {
                scoped_lock l(globalLock);
                surfaceWindowMap[*pSurface] = getWindow(pCreateInfo);
            }
            catch (...)
            {
                // the overlay handles unknown windows
                handleException(function);
            }
        }
        return result;
    }

    VkResult VKAPI_CALL vkBasalt_CreateXlibSurfaceKHR(VkInstance                   instance,
                                                      const void*                  pCreateInfo,
                                                      const VkAllocationCallbacks* pAllocator,
                                                      VkSurfaceKHR*                pSurface)
    try
    {
        return createX11Surface("vkCreateXlibSurfaceKHR", getXlibSurfaceWindow, instance, pCreateInfo, pAllocator, pSurface);
    }
    catch (...)
    {
        return handleException("vkCreateXlibSurfaceKHR");
    }

    VkResult VKAPI_CALL vkBasalt_CreateXcbSurfaceKHR(VkInstance                   instance,
                                                     const void*                  pCreateInfo,
                                                     const VkAllocationCallbacks* pAllocator,
                                                     VkSurfaceKHR*                pSurface)
    try
    {
        return createX11Surface("vkCreateXcbSurfaceKHR", getXcbSurfaceWindow, instance, pCreateInfo, pAllocator, pSurface);
    }
    catch (...)
    {
        return handleException("vkCreateXcbSurfaceKHR");
    }

    void VKAPI_CALL vkBasalt_DestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks* pAllocator)
    {
        PFN_vkDestroySurfaceKHR destroyFunc;
        {
            scoped_lock l(globalLock);
            Logger::trace("vkDestroySurfaceKHR");

            surfaceWindowMap.erase(surface);
            destroyFunc = findNextInstanceFunction<PFN_vkDestroySurfaceKHR>(instance, "vkDestroySurfaceKHR");
        }
        if (destroyFunc)
        {
            destroyFunc(instance, surface, pAllocator);
        }
    }

    // Copies the start of a VkDeviceCreateInfo pNext chain up to and including VkPhysicalDeviceFeatures2, so that the features can be changed
    // without writing to the memory of the application. The copied structs are stored in memory.
    // Returns nullptr if there is an unknown struct in front of VkPhysicalDeviceFeatures2.
    VkPhysicalDeviceFeatures2* copyFeaturesChain(const void*& pNext, std::vector<std::unique_ptr<char[]>>& memory)
    {
        const void*  newNext  = nullptr;
        const void** previous = &newNext;
        for (auto pStruct = (const VkBaseInStructure*) pNext; pStruct; pStruct = pStruct->pNext)
        {
            size_t size;
            switch (pStruct->sType)
            {
                case VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO: size = sizeof(VkLayerDeviceCreateInfo); break;
                case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2: size = sizeof(VkPhysicalDeviceFeatures2); break;
                case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES: size = sizeof(VkPhysicalDeviceVulkan11Features); break;
                case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES: size = sizeof(VkPhysicalDeviceVulkan12Features); break;
                case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES: size = sizeof(VkPhysicalDeviceVulkan13Features); break;
                default: return nullptr;
            }

            memory.push_back(std::make_unique<char[]>(size));
            std::memcpy(memory.back().get(), pStruct, size);
            auto pCopy = (VkBaseInStructure*) memory.back().get();
            *previous  = pCopy;
            previous   = (const void**) &pCopy->pNext;

            if (pStruct->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
            {
                pNext = newNext;
                return (VkPhysicalDeviceFeatures2*) pCopy;
            }
        }
        return nullptr;
    }

    // Returns the queue that should be used for the effects or nullptr if there is none
    const VkDeviceQueueCreateInfo*
    findGraphicsQueueInfo(const InstanceDispatch& vki, VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* pCreateInfo)
    {
        uint32_t count = 0;

        vki.GetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, nullptr);

        std::vector<VkQueueFamilyProperties> queueProperties(count);

        vki.GetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, queueProperties.data());

        const VkDeviceQueueCreateInfo* flaggedQueueInfo = nullptr;
        for (uint32_t i = 0; i < pCreateInfo->queueCreateInfoCount; i++)
        {
            auto& queueInfo = pCreateInfo->pQueueCreateInfos[i];
            if (queueInfo.queueFamilyIndex < count && (queueProperties[queueInfo.queueFamilyIndex].queueFlags & VK_QUEUE_GRAPHICS_BIT))
            {
                if (!queueInfo.flags)
                {
                    return &queueInfo;
                }
                // for example a protected queue, only use it if there is nothing else
                flaggedQueueInfo = flaggedQueueInfo ? flaggedQueueInfo : &queueInfo;
            }
        }
        return flaggedQueueInfo;
    }

    bool isSwapchainEnabled(const VkDeviceCreateInfo* pCreateInfo)
    {
        for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; i++)
        {
            if (!std::strcmp(pCreateInfo->ppEnabledExtensionNames[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME))
            {
                return true;
            }
        }
        return false;
    }

    // Sets everything up that is needed to apply effects on a new device
    void setupLogicalDevice(LogicalDevice* pLogicalDevice, const VkDeviceQueueCreateInfo& queueInfo)
    {
        if (!queueInfo.flags)
        {
            pLogicalDevice->vkd.GetDeviceQueue(pLogicalDevice->device, queueInfo.queueFamilyIndex, 0, &pLogicalDevice->queue);
        }
        else if (pLogicalDevice->vkd.GetDeviceQueue2)
        {
            VkDeviceQueueInfo2 deviceQueueInfo;
            deviceQueueInfo.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_INFO_2;
            deviceQueueInfo.pNext            = nullptr;
            deviceQueueInfo.flags            = queueInfo.flags;
            deviceQueueInfo.queueFamilyIndex = queueInfo.queueFamilyIndex;
            deviceQueueInfo.queueIndex       = 0;
            pLogicalDevice->vkd.GetDeviceQueue2(pLogicalDevice->device, &deviceQueueInfo, &pLogicalDevice->queue);
        }
        if (!pLogicalDevice->queue)
        {
            throw std::runtime_error("the graphics queue is not available");
        }
        Logger::debug("Found graphics capable queue");
        pLogicalDevice->queueFamilyIndex = queueInfo.queueFamilyIndex;

        initializeDispatchTable(pLogicalDevice->queue, pLogicalDevice->device);

        VkCommandPoolCreateInfo commandPoolCreateInfo;
        commandPoolCreateInfo.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        commandPoolCreateInfo.pNext            = nullptr;
        commandPoolCreateInfo.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; // for the overlay
        commandPoolCreateInfo.queueFamilyIndex = queueInfo.queueFamilyIndex;

        VkCommandPool commandPool;
        VkResult      result = pLogicalDevice->vkd.CreateCommandPool(pLogicalDevice->device, &commandPoolCreateInfo, nullptr, &commandPool);
        ASSERT_VULKAN(result);
        pLogicalDevice->commandPool = commandPool;
    }

    VkResult VKAPI_CALL vkBasalt_CreateDevice(VkPhysicalDevice             physicalDevice,
                                              const VkDeviceCreateInfo*    pCreateInfo,
                                              const VkAllocationCallbacks* pAllocator,
                                              VkDevice*                    pDevice)
    try
    {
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

        PFN_vkGetInstanceProcAddr gipa      = layerCreateInfo->u.pLayerInfo->pfnNextGetInstanceProcAddr;
        PFN_vkGetDeviceProcAddr   gdpa      = layerCreateInfo->u.pLayerInfo->pfnNextGetDeviceProcAddr;
        VkLayerDeviceLink*        nextLayer = layerCreateInfo->u.pLayerInfo->pNext;

        // move chain on for next layer, has to happen before we copy the chain
        layerCreateInfo->u.pLayerInfo = nextLayer;

        std::shared_ptr<LogicalDevice> pLogicalDevice(new LogicalDevice());
        pLogicalDevice->physicalDevice = physicalDevice;

        uint32_t instanceVersion;
        {
            scoped_lock l(globalLock);

            auto found = instanceDispatchMap.find(GetKey(physicalDevice));
            if (found == instanceDispatchMap.end())
            {
                return VK_ERROR_INITIALIZATION_FAILED;
            }
            pLogicalDevice->vki      = found->second;
            pLogicalDevice->instance = instanceMap[GetKey(physicalDevice)];
            instanceVersion          = instanceVersionMap[GetKey(physicalDevice)];
        }

        PFN_vkCreateDevice createFunc = (PFN_vkCreateDevice) gipa(VK_NULL_HANDLE, "vkCreateDevice");
        if (!createFunc)
        {
            createFunc = (PFN_vkCreateDevice) gipa(pLogicalDevice->instance, "vkCreateDevice");
        }
        if (!createFunc)
        {
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        VkDeviceCreateInfo                   modifiedCreateInfo = *pCreateInfo;
        std::vector<const char*>             enabledExtensionNames;
        VkPhysicalDeviceFeatures             deviceFeatures = {};
        std::vector<std::unique_ptr<char[]>> chainMemory;
        const VkDeviceQueueCreateInfo*       graphicsQueueInfo = nullptr;

        // Without a swapchain there is nothing to do for us, that is the case for compute or offscreen rendering
        if (!isSwapchainEnabled(pCreateInfo) || !isActivated())
        {
            Logger::debug("not activated or no swapchain support requested, staying passive");
            pLogicalDevice->passThrough = true;
        }
        else
        {
            try
            {
                graphicsQueueInfo = findGraphicsQueueInfo(pLogicalDevice->vki, physicalDevice, pCreateInfo);
                if (!graphicsQueueInfo)
                {
                    throw std::runtime_error("the application does not use a graphics queue");
                }

                // check and activate extentions
                uint32_t extensionCount = 0;

                pLogicalDevice->vki.EnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extensionCount, nullptr);
                std::vector<VkExtensionProperties> extensionProperties(extensionCount);
                pLogicalDevice->vki.EnumerateDeviceExtensionProperties(physicalDevice, nullptr, &extensionCount, extensionProperties.data());

                auto isExtensionSupported = [&](const std::string& name) {
                    return std::any_of(extensionProperties.begin(), extensionProperties.end(), [&](const VkExtensionProperties& properties) {
                        return properties.extensionName == name;
                    });
                };

                VkPhysicalDeviceProperties deviceProps;
                pLogicalDevice->vki.GetPhysicalDeviceProperties(physicalDevice, &deviceProps);
                const uint32_t deviceVersion = std::min(deviceProps.apiVersion, instanceVersion);

                if (modifiedCreateInfo.enabledExtensionCount)
                {
                    enabledExtensionNames =
                        std::vector<const char*>(modifiedCreateInfo.ppEnabledExtensionNames,
                                                 modifiedCreateInfo.ppEnabledExtensionNames + modifiedCreateInfo.enabledExtensionCount);
                }

                if (deviceVersion >= VK_API_VERSION_1_2)
                {
                    pLogicalDevice->supportsImageFormatList = true;
                }
                else if (isExtensionSupported("VK_KHR_image_format_list"))
                {
                    pLogicalDevice->supportsImageFormatList = true;
                    addUniqueCString(enabledExtensionNames, "VK_KHR_image_format_list");
                }

                // needs VK_KHR_image_format_list and VK_KHR_maintenance2, which is part of Vulkan 1.1
                if (isExtensionSupported("VK_KHR_swapchain_mutable_format") && pLogicalDevice->supportsImageFormatList
                    && deviceVersion >= VK_API_VERSION_1_1)
                {
                    Logger::debug("activating mutable_format");
                    pLogicalDevice->supportsMutableFormat = true;
                    addUniqueCString(enabledExtensionNames, "VK_KHR_swapchain_mutable_format");
                }
                modifiedCreateInfo.ppEnabledExtensionNames = enabledExtensionNames.data();
                modifiedCreateInfo.enabledExtensionCount   = enabledExtensionNames.size();

                // Active needed Features
                VkPhysicalDeviceFeatures supportedFeatures = {};
                pLogicalDevice->vki.GetPhysicalDeviceFeatures(physicalDevice, &supportedFeatures);
                pLogicalDevice->supportsImageGatherExtended = supportedFeatures.shaderImageGatherExtended;
                if (supportedFeatures.shaderImageGatherExtended)
                {
                    auto pStruct = (const VkBaseInStructure*) pCreateInfo->pNext;
                    while (pStruct && pStruct->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
                    {
                        pStruct = pStruct->pNext;
                    }

                    if (!pStruct)
                    {
                        if (modifiedCreateInfo.pEnabledFeatures)
                        {
                            deviceFeatures = *(modifiedCreateInfo.pEnabledFeatures);
                        }
                        deviceFeatures.shaderImageGatherExtended = VK_TRUE;
                        modifiedCreateInfo.pEnabledFeatures      = &deviceFeatures;
                    }
                    // pEnabledFeatures is not allowed together with VkPhysicalDeviceFeatures2
                    else if (!((const VkPhysicalDeviceFeatures2*) pStruct)->features.shaderImageGatherExtended)
                    {
                        if (auto pFeatures = copyFeaturesChain(modifiedCreateInfo.pNext, chainMemory))
                        {
                            pFeatures->features.shaderImageGatherExtended = VK_TRUE;
                        }
                        else
                        {
                            // Only needed by some ReShade shaders and in practice drivers don't depend on it
                            Logger::debug("could not enable shaderImageGatherExtended");
                        }
                    }
                }
            }
            catch (const std::exception& e)
            {
                reportProblem(std::string("vkBasalt can not be used with this application, no effects are applied: ") + e.what());
                pLogicalDevice->passThrough = true;
            }
        }

        VkResult ret = createFunc(physicalDevice, pLogicalDevice->passThrough ? pCreateInfo : &modifiedCreateInfo, pAllocator, pDevice);

        if (ret != VK_SUCCESS && !pLogicalDevice->passThrough)
        {
            const std::string reason = vkResultToString(ret);

            pLogicalDevice->passThrough = true;
            // the next layer has already moved the chain on
            layerCreateInfo->u.pLayerInfo = nextLayer;
            ret                           = createFunc(physicalDevice, pCreateInfo, pAllocator, pDevice);
            if (ret == VK_SUCCESS)
            {
                reportProblem("The graphics device could not be created with the features needed by vkBasalt, no effects are applied: " + reason);
            }
        }

        if (ret != VK_SUCCESS)
        {
            return ret;
        }

        pLogicalDevice->device = *pDevice;
        fillDispatchTableDevice(*pDevice, gdpa, &pLogicalDevice->vkd);

        try
        {
            if (!pLogicalDevice->passThrough)
            {
                try
                {
                    setupLogicalDevice(pLogicalDevice.get(), *graphicsQueueInfo);
                }
                catch (const std::exception& e)
                {
                    reportProblem(std::string("vkBasalt could not be initialized, no effects are applied: ") + e.what());
                    pLogicalDevice->passThrough = true;
                }
            }

            scoped_lock l(globalLock);
            deviceMap[GetKey(*pDevice)] = pLogicalDevice;
        }
        catch (...)
        {
            pLogicalDevice->vkd.DestroyCommandPool(*pDevice, pLogicalDevice->commandPool, nullptr);
            pLogicalDevice->vkd.DestroyDevice(*pDevice, pAllocator);
            throw;
        }

        return VK_SUCCESS;
    }
    catch (...)
    {
        return handleException("vkCreateDevice");
    }

    void VKAPI_CALL vkBasalt_DestroyDevice(VkDevice device, const VkAllocationCallbacks* pAllocator)
    {
        if (!device)
            return;

        std::shared_ptr<LogicalDevice> pLogicalDevice;
        {
            scoped_lock l(globalLock);

            Logger::trace("vkDestroyDevice");

            pLogicalDevice = findLogicalDevice(device);
            if (!pLogicalDevice)
            {
                return;
            }

            // the application should have destroyed all its swapchains already
            for (auto it = swapchainMap.begin(); it != swapchainMap.end();)
            {
                if (it->second->pLogicalDevice == pLogicalDevice.get())
                {
                    it->second->destroy();
                    it = swapchainMap.erase(it);
                }
                else
                {
                    it++;
                }
            }

            for (auto& depthImageView : pLogicalDevice->depthImageViews)
            {
                pLogicalDevice->vkd.DestroyImageView(device, depthImageView, nullptr);
            }

            if (pLogicalDevice->commandPool != VK_NULL_HANDLE)
            {
                Logger::debug("DestroyCommandPool");
                pLogicalDevice->vkd.DestroyCommandPool(device, pLogicalDevice->commandPool, nullptr);
            }

            deviceMap.erase(GetKey(device));
        }

        pLogicalDevice->vkd.DestroyDevice(device, pAllocator);
    }

    // globalLock has to be held, assumes that everything is supported if that is unknown
    bool supportsSurfaceUsage(const LogicalDevice* pLogicalDevice, VkSurfaceKHR surface, VkImageUsageFlags usage)
    {
        auto getCapabilities = findNextInstanceFunction<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(
            pLogicalDevice->instance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");

        VkSurfaceCapabilitiesKHR capabilities;
        return !getCapabilities || getCapabilities(pLogicalDevice->physicalDevice, surface, &capabilities) != VK_SUCCESS
               || (capabilities.supportedUsageFlags & usage) == usage;
    }

    // Returns why effects can't be applied to a swapchain or an empty string if they can
    std::string getUnsupportedReason(const LogicalDevice* pLogicalDevice, const VkSwapchainCreateInfoKHR& createInfo)
    {
        if (createInfo.imageArrayLayers > 1)
        {
            return "stereoscopic images are not supported";
        }
        if (createInfo.flags & (VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR | VK_SWAPCHAIN_CREATE_SPLIT_INSTANCE_BIND_REGIONS_BIT_KHR))
        {
            return "protected images or images of multiple graphics devices are not supported";
        }
        if (createInfo.presentMode == VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR
            || createInfo.presentMode == VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR)
        {
            return "shared present modes are not supported";
        }
        for (VkFormat format : {convertToUNORM(createInfo.imageFormat), convertToSRGB(createInfo.imageFormat)})
        {
            const VkFormatFeatureFlags neededFeatures =
                VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
            VkFormatProperties properties;
            pLogicalDevice->vki.GetPhysicalDeviceFormatProperties(pLogicalDevice->physicalDevice, format, &properties);
            if ((properties.optimalTilingFeatures & neededFeatures) != neededFeatures)
            {
                return "the image format " + std::to_string(format) + " is not supported";
            }
        }
        return "";
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkBasalt_CreateSwapchainKHR(VkDevice                        device,
                                                               const VkSwapchainCreateInfoKHR* pCreateInfo,
                                                               const VkAllocationCallbacks*    pAllocator,
                                                               VkSwapchainKHR*                 pSwapchain)
    try
    {
        std::unique_lock<std::mutex> l(globalLock);

        Logger::trace("vkCreateSwapchainKHR");

        std::shared_ptr<LogicalDevice> pLogicalDevice = findLogicalDevice(device);
        if (!pLogicalDevice)
        {
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        if (pLogicalDevice->passThrough)
        {
            l.unlock();
            return pLogicalDevice->vkd.CreateSwapchainKHR(device, pCreateInfo, pAllocator, pSwapchain);
        }

        VkSwapchainCreateInfoKHR modifiedCreateInfo = *pCreateInfo;
        VkSwapchainCreateInfoKHR retryCreateInfo    = *pCreateInfo;

        std::string problem = getUnsupportedReason(pLogicalDevice.get(), *pCreateInfo);

        if (problem.empty())
        {
            VkFormat format      = pCreateInfo->imageFormat;
            VkFormat srgbFormat  = convertToSRGB(format);
            VkFormat unormFormat = convertToUNORM(format);
            Logger::debug("format " + std::to_string(format));
            Logger::debug(std::to_string(srgbFormat) + " " + std::to_string(unormFormat));

            std::shared_ptr<LogicalSwapchain> pLogicalSwapchain(new LogicalSwapchain());
            pLogicalSwapchain->pLogicalDevice            = pLogicalDevice.get();
            pLogicalSwapchain->swapchainCreateInfo       = *pCreateInfo;
            pLogicalSwapchain->swapchainCreateInfo.pNext = nullptr;
            pLogicalSwapchain->imageExtent               = pCreateInfo->imageExtent;
            pLogicalSwapchain->format                    = format;
            if (pCreateInfo->imageSharingMode == VK_SHARING_MODE_CONCURRENT)
            {
                pLogicalSwapchain->queueFamilyIndices.assign(pCreateInfo->pQueueFamilyIndices,
                                                             pCreateInfo->pQueueFamilyIndices + pCreateInfo->queueFamilyIndexCount);
            }
            pLogicalSwapchain->swapchainCreateInfo.queueFamilyIndexCount = pLogicalSwapchain->queueFamilyIndices.size();
            pLogicalSwapchain->swapchainCreateInfo.pQueueFamilyIndices   = pLogicalSwapchain->queueFamilyIndices.data();

            // the formats needed by the effects
            std::vector<VkFormat> viewFormats = {unormFormat};
            if (srgbFormat != unormFormat)
            {
                viewFormats.push_back(srgbFormat);
            }

            const VkImageFormatListCreateInfo* appFormatList = nullptr;
            for (auto pStruct = (const VkBaseInStructure*) pCreateInfo->pNext; pStruct; pStruct = pStruct->pNext)
            {
                if (pStruct->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO)
                {
                    appFormatList = (const VkImageFormatListCreateInfo*) pStruct;
                    break;
                }
            }
            bool appListIsSufficient = false;
            if (appFormatList)
            {
                std::vector<VkFormat>& appFormats = pLogicalSwapchain->appFormats;
                appFormats.assign(appFormatList->pViewFormats, appFormatList->pViewFormats + appFormatList->viewFormatCount);

                appListIsSufficient = std::all_of(viewFormats.begin(), viewFormats.end(), [&](VkFormat viewFormat) {
                    return std::find(appFormats.begin(), appFormats.end(), viewFormat) != appFormats.end();
                });
            }

            auto isUsageSupported = [&](VkImageUsageFlags usage) {
                return supportsSurfaceUsage(pLogicalDevice.get(), pCreateInfo->surface, usage);
            };

            // copies write to the swapchain images and the overlay is drawn on them
            const VkImageUsageFlags transferUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            // we want to use the swapchain images as output of the graphics pipeline
            const VkImageUsageFlags mutableUsage = transferUsage | VK_IMAGE_USAGE_SAMPLED_BIT;

            // The effects write directly to the swapchain images if possible, otherwise the result gets copied to them.
            // There can only be one format list in the chain, so the one of the application has to be sufficient
            const bool mutableFormat =
                pLogicalDevice->supportsMutableFormat && (!appFormatList || appListIsSufficient) && isUsageSupported(mutableUsage);
            pLogicalSwapchain->mutableFormat = mutableFormat;

            // Extra effects need a copy of the image that the configured effects end in. Without mutable formats that is not a swapchain image.
            pLogicalSwapchain->supportsExtraEffects = !mutableFormat || isUsageSupported(VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

            // Keep the usage of the application, since it gets the real images if the effects can't be created
            modifiedCreateInfo.imageUsage |= mutableFormat ? mutableUsage : transferUsage;
            if (mutableFormat && pLogicalSwapchain->supportsExtraEffects)
            {
                modifiedCreateInfo.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            }
            // we use the images before the application acquires them
            modifiedCreateInfo.flags &= ~VK_SWAPCHAIN_CREATE_DEFERRED_MEMORY_ALLOCATION_BIT_EXT;

            VkImageFormatListCreateInfoKHR imageFormatListCreateInfo;
            if (mutableFormat)
            {
                modifiedCreateInfo.flags |= VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR;

                if (!appFormatList)
                {
                    imageFormatListCreateInfo.sType           = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO_KHR;
                    imageFormatListCreateInfo.pNext           = modifiedCreateInfo.pNext;
                    imageFormatListCreateInfo.viewFormatCount = viewFormats.size();
                    imageFormatListCreateInfo.pViewFormats    = viewFormats.data();

                    modifiedCreateInfo.pNext = &imageFormatListCreateInfo;
                }
            }

            if (isUsageSupported(transferUsage))
            {
                VkResult result = pLogicalDevice->vkd.CreateSwapchainKHR(device, &modifiedCreateInfo, pAllocator, pSwapchain);
                if (result >= VK_SUCCESS)
                {
                    try
                    {
                        swapchainMap[*pSwapchain] = pLogicalSwapchain;
                    }
                    catch (...)
                    {
                        // unknown swapchains are not touched, so this one just has no effects
                        handleException("vkCreateSwapchainKHR");
                    }
                    return result;
                }
                problem = vkResultToString(result);
                // the old swapchain is retired even if the creation failed and must not be used again
                retryCreateInfo.oldSwapchain = VK_NULL_HANDLE;
            }
            else
            {
                problem = "copying to them or drawing on them is not supported";
            }
        }

        // There are no effects without our changes, but at least the application works
        VkResult result = pLogicalDevice->vkd.CreateSwapchainKHR(device, &retryCreateInfo, pAllocator, pSwapchain);
        if (result >= VK_SUCCESS)
        {
            // could still contain a swapchain that was destroyed without us noticing
            swapchainMap.erase(*pSwapchain);
            reportProblem("No effects are applied to a window, because its images can not be used by vkBasalt: " + problem);
        }
        return result;
    }
    catch (...)
    {
        return handleException("vkCreateSwapchainKHR");
    }

    // Tries to create everything that is needed to apply the effects.
    // Returns false if that is not possible, nothing is left in this case and the real swapchain images have to be used.
    bool setupSwapchain(LogicalSwapchain* pLogicalSwapchain) noexcept
    {
        try
        {
            LogicalDevice* pLogicalDevice = pLogicalSwapchain->pLogicalDevice;

            // Not the effects option, because saving can add effects to it
            EffectState& effectState     = getEffectState();
            size_t       configuredCount = effectState.getConfiguredCount();

            // The application needs other images than the swapchain images even without a configured effect
            if (configuredCount == 0)
            {
                pLogicalSwapchain->mutableFormat        = false;
                pLogicalSwapchain->supportsExtraEffects = true;
            }

            // create 1 more set of images when we can't use the swapchain it self
            uint32_t fakeImageCount = pLogicalSwapchain->imageCount * (configuredCount + !pLogicalSwapchain->mutableFormat);

            pLogicalSwapchain->fakeImages = createFakeSwapchainImages(pLogicalDevice,
                                                                      pLogicalSwapchain->swapchainCreateInfo,
                                                                      fakeImageCount,
                                                                      pLogicalSwapchain->fakeImageMemory,
                                                                      pLogicalSwapchain->appFormats);
            if (pLogicalSwapchain->fakeImages.empty())
            {
                throw std::runtime_error("there is not enough graphics memory for the images of the effects");
            }
            Logger::debug("created fake swapchain images");

            pLogicalSwapchain->effects.resize(effectState.count());
            pLogicalSwapchain->effectSettings.resize(effectState.count());
            pLogicalSwapchain->appliedSettings.resize(effectState.count());

            auto createTransfer = [&](const std::vector<VkImage>& inputImages, const std::vector<VkImage>& outputImages) {
                return std::make_shared<TransferEffect>(
                    pLogicalDevice, pLogicalSwapchain->format, pLogicalSwapchain->imageExtent, inputImages, outputImages, getConfig());
            };

            for (size_t i = 0; i < configuredCount; i++)
            {
                pLogicalSwapchain->bypasses.push_back(
                    createTransfer(getChainImages(pLogicalSwapchain, i), getChainImages(pLogicalSwapchain, i + 1)));
                loadEffect(pLogicalDevice, pLogicalSwapchain, i, true);
            }
            if (!pLogicalSwapchain->mutableFormat)
                pLogicalSwapchain->finalTransfer = createTransfer(getChainImages(pLogicalSwapchain, configuredCount), pLogicalSwapchain->images);

            // the ones that are already on stay on if the game creates a new swapchain
            loadExtraEffects(pLogicalDevice, pLogicalSwapchain);
            pLogicalSwapchain->settingsThrottle.setApplied(getConfig()->getRevision());

            Logger::debug("effect count: " + std::to_string(configuredCount));

            createEffectCommandBuffers(pLogicalSwapchain);

            pLogicalSwapchain->semaphores = createSemaphores(pLogicalDevice, pLogicalSwapchain->imageCount);
            Logger::debug("created semaphores");

            pLogicalSwapchain->defaultTransfer = createTransfer(getChainImages(pLogicalSwapchain, 0), pLogicalSwapchain->images);

            pLogicalSwapchain->commandBuffersNoEffect = allocateCommandBuffer(pLogicalDevice, pLogicalSwapchain->imageCount);

            writeCommandBuffers(pLogicalDevice,
                                {pLogicalSwapchain->defaultTransfer},
                                VK_NULL_HANDLE,
                                VK_NULL_HANDLE,
                                VK_FORMAT_UNDEFINED,
                                pLogicalSwapchain->commandBuffersNoEffect);
            return true;
        }
        catch (const std::exception& e)
        {
            pLogicalSwapchain->destroy();
            reportProblem(std::string("The effects could not be set up and are not applied to a window: ") + e.what());
        }
        return false;
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkBasalt_GetSwapchainImagesKHR(VkDevice       device,
                                                                  VkSwapchainKHR swapchain,
                                                                  uint32_t*      pCount,
                                                                  VkImage*       pSwapchainImages)
    try
    {
        std::unique_lock<std::mutex> l(globalLock);
        Logger::trace("vkGetSwapchainImagesKHR " + std::to_string(*pCount));

        std::shared_ptr<LogicalDevice> pLogicalDevice = findLogicalDevice(device);
        if (!pLogicalDevice)
        {
            return VK_ERROR_DEVICE_LOST;
        }

        LogicalSwapchain* pLogicalSwapchain = findActiveSwapchain(pLogicalDevice.get(), swapchain);

        if (pLogicalSwapchain && pSwapchainImages)
        {
            // If the images got already requested once, return them again instead of creating new images
            if (pLogicalSwapchain->fakeImages.empty())
            {
                uint32_t imageCount = 0;
                VkResult result     = pLogicalDevice->vkd.GetSwapchainImagesKHR(device, swapchain, &imageCount, nullptr);
                if (result == VK_SUCCESS)
                {
                    pLogicalSwapchain->images.resize(imageCount);
                    result = pLogicalDevice->vkd.GetSwapchainImagesKHR(device, swapchain, &imageCount, pLogicalSwapchain->images.data());
                }
                if (result < VK_SUCCESS)
                {
                    return result;
                }
                pLogicalSwapchain->images.resize(imageCount);
                pLogicalSwapchain->imageCount = imageCount;

                pLogicalSwapchain->passThrough = !imageCount || !setupSwapchain(pLogicalSwapchain);
            }

            if (!pLogicalSwapchain->passThrough)
            {
                *pCount = std::min<uint32_t>(*pCount, pLogicalSwapchain->imageCount);
                std::memcpy(pSwapchainImages, pLogicalSwapchain->fakeImages.data(), sizeof(VkImage) * (*pCount));
                return *pCount < pLogicalSwapchain->imageCount ? VK_INCOMPLETE : VK_SUCCESS;
            }
        }

        l.unlock();
        return pLogicalDevice->vkd.GetSwapchainImagesKHR(device, swapchain, pCount, pSwapchainImages);
    }
    catch (...)
    {
        return handleException("vkGetSwapchainImagesKHR");
    }

    // whether the user opened the overlay, needs the globalLock
    bool showOverlay = false;

    // An invalid key is reported and never pressed
    KeyPress getConfiguredKey(const std::string& option, const std::string& defaultKey)
    {
        const std::string name = getConfig()->getOption<std::string>(option, defaultKey);

        KeyPress key(name);
        if (!key.isValid())
            reportProblem("The " + option + " \"" + name + "\" is invalid and can not be used");
        return key;
    }

    // Returns true if the overlay was opened just now, globalLock has to be held
    bool handleKeys() noexcept
    {
        try
        {
            static KeyPress toggleKey  = getConfiguredKey("toggleKey", "Home");
            static KeyPress overlayKey = getConfiguredKey("overlayKey", "End");

            EffectState& effectState = getEffectState();
            if (toggleKey.isNewPress())
                effectState.setActive(!effectState.isActive());

            if (overlayKey.isNewPress())
            {
                showOverlay = !showOverlay;
                return showOverlay;
            }
        }
        catch (const std::exception& e)
        {
            reportProblem(std::string("The keys for the effects and the overlay do not work: ") + e.what());
        }
        return false;
    }

    // Returns VK_NULL_HANDLE if there is no overlay to draw, otherwise see Overlay::draw. globalLock has to be held
    VkCommandBuffer drawOverlay(LogicalSwapchain* pLogicalSwapchain, uint32_t imageIndex, bool overlayOpened, VkFence& fence) noexcept
    {
        std::unique_ptr<Overlay>& pOverlay = pLogicalSwapchain->pOverlay;
        try
        {
            if (!showOverlay)
            {
                if (pOverlay)
                    pOverlay->hide();
                return VK_NULL_HANDLE;
            }

            if (!pOverlay)
            {
                VkFormat format = pLogicalSwapchain->format;
                auto     window = surfaceWindowMap.find(pLogicalSwapchain->swapchainCreateInfo.surface);

                // without mutable formats only the format of the swapchain itself can be used
                pOverlay = std::make_unique<Overlay>(pLogicalSwapchain->pLogicalDevice,
                                                     pLogicalSwapchain->mutableFormat ? convertToUNORM(format) : format,
                                                     pLogicalSwapchain->imageExtent,
                                                     pLogicalSwapchain->images,
                                                     window != surfaceWindowMap.end() ? window->second : 0,
                                                     getConfig()->getOption<bool>("overlayBlockInput", true));
            }
            if (overlayOpened)
                pOverlay->show();
            return pOverlay->draw(imageIndex, getEffectState(), pLogicalSwapchain->effectSettings, *getConfig(), fence);
        }
        catch (const std::exception& e)
        {
            // also gives the input back to the game
            pOverlay.reset();
            showOverlay = false;
            fence       = VK_NULL_HANDLE;
            reportProblem(std::string("The overlay could not be shown: ") + e.what());
        }
        return VK_NULL_HANDLE;
    }

    // Applies all changes since the last frame, globalLock has to be held
    void updateEffects(LogicalSwapchain* pLogicalSwapchain) noexcept
    {
        try
        {
            updateEffectChain(pLogicalSwapchain->pLogicalDevice, pLogicalSwapchain);
        }
        catch (const std::exception& e)
        {
            // try it again after the next change and not for every frame
            pLogicalSwapchain->effectRevision = getEffectState().getRevision();
            reportProblem(std::string("The changes of the effects could not be applied: ") + e.what());
        }

        for (size_t i = 0; i < pLogicalSwapchain->effects.size(); i++)
        {
            if (!pLogicalSwapchain->effects[i] || (i >= getEffectState().getConfiguredCount() && !getEffectState().isEnabled(i)))
                continue;
            try
            {
                pLogicalSwapchain->effects[i]->updateEffect();
            }
            catch (const std::exception& e)
            {
                reportProblem("The effect \"" + getEffectState().getName(i) + "\" could not be updated and might look wrong: " + e.what());
            }
        }
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkBasalt_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* pPresentInfo)
    try
    {
        std::unique_lock<std::mutex> l(globalLock);

        std::shared_ptr<LogicalDevice> pLogicalDevice = findLogicalDevice(queue);
        if (!pLogicalDevice)
        {
            return VK_ERROR_DEVICE_LOST;
        }

        // nullptr for swapchains without effects
        std::vector<LogicalSwapchain*> logicalSwapchains(pPresentInfo->swapchainCount);
        for (uint32_t i = 0; i < pPresentInfo->swapchainCount && !pLogicalDevice->passThrough; i++)
        {
            LogicalSwapchain* pLogicalSwapchain = findActiveSwapchain(pLogicalDevice.get(), pPresentInfo->pSwapchains[i]);
            // the setup only happens when the images get requested
            if (pLogicalSwapchain && pPresentInfo->pImageIndices[i] < pLogicalSwapchain->commandBuffersNoEffect.size())
            {
                logicalSwapchains[i] = pLogicalSwapchain;
            }
        }

        if (std::all_of(logicalSwapchains.begin(), logicalSwapchains.end(), [](auto pLogicalSwapchain) { return !pLogicalSwapchain; }))
        {
            l.unlock();
            return pLogicalDevice->vkd.QueuePresentKHR(queue, pPresentInfo);
        }

        const bool overlayOpened = handleKeys();

        std::vector<VkSemaphore> presentSemaphores;
        presentSemaphores.reserve(pPresentInfo->swapchainCount);

        // the first thing that reads the image is either an effect or a copy
        std::vector<VkPipelineStageFlags> waitStages(pPresentInfo->waitSemaphoreCount,
                                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);

        for (unsigned int i = 0; i < (*pPresentInfo).swapchainCount; i++)
        {
            uint32_t          index             = (*pPresentInfo).pImageIndices[i];
            LogicalSwapchain* pLogicalSwapchain = logicalSwapchains[i];
            if (!pLogicalSwapchain)
            {
                continue;
            }

            // Before the effects, so that changes are visible immediately
            VkFence         overlayFence         = VK_NULL_HANDLE;
            VkCommandBuffer overlayCommandBuffer = drawOverlay(pLogicalSwapchain, index, overlayOpened, overlayFence);

            updateEffects(pLogicalSwapchain);

            // the command buffers with the effects are missing if they could not be recreated
            const bool useEffects = getEffectState().shouldApply() && index < pLogicalSwapchain->commandBuffersEffect.size();

            VkCommandBuffer commandBuffers[] = {
                useEffects ? pLogicalSwapchain->commandBuffersEffect[index] : pLogicalSwapchain->commandBuffersNoEffect[index],
                overlayCommandBuffer,
            };

            // The first submission waits for the application and the presentation waits for all submissions.
            // This is also correct for swapchains without effects in the same presentation.
            const bool   isFirst = presentSemaphores.empty();
            VkSubmitInfo submitInfo;
            submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            submitInfo.pNext              = nullptr;
            submitInfo.waitSemaphoreCount = isFirst ? pPresentInfo->waitSemaphoreCount : 0;
            submitInfo.pWaitSemaphores    = isFirst ? pPresentInfo->pWaitSemaphores : nullptr;
            submitInfo.pWaitDstStageMask  = isFirst ? waitStages.data() : nullptr;
            submitInfo.commandBufferCount   = overlayCommandBuffer ? 2 : 1;
            submitInfo.pCommandBuffers      = commandBuffers;
            submitInfo.signalSemaphoreCount = 1;
            submitInfo.pSignalSemaphores    = &(pLogicalSwapchain->semaphores[index]);

            VkResult vr = pLogicalDevice->vkd.QueueSubmit(pLogicalDevice->queue, 1, &submitInfo, overlayFence);

            if (vr == VK_ERROR_DEVICE_LOST)
            {
                return vr;
            }
            if (vr != VK_SUCCESS)
            {
                // The image is outdated, but presenting it keeps the application running
                reportProblem("A frame could not be processed: " + vkResultToString(vr));
                // it would wait for its fence, which doesn't get signaled anymore
                if (overlayFence)
                {
                    pLogicalSwapchain->pOverlay.reset();
                }
                continue;
            }

            presentSemaphores.push_back(pLogicalSwapchain->semaphores[index]);
        }

        VkPresentInfoKHR presentInfo = *pPresentInfo;
        // without a submission the semaphores of the application are still unused
        if (!presentSemaphores.empty())
        {
            presentInfo.waitSemaphoreCount = presentSemaphores.size();
            presentInfo.pWaitSemaphores    = presentSemaphores.data();
        }

        return pLogicalDevice->vkd.QueuePresentKHR(queue, &presentInfo);
    }
    catch (...)
    {
        return handleException("vkQueuePresentKHR");
    }

    VKAPI_ATTR void VKAPI_CALL vkBasalt_DestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks* pAllocator)
    {
        if (!swapchain)
            return;

        std::unique_lock<std::mutex> l(globalLock);
        // we need to delete the infos of the oldswapchain

        Logger::trace("vkDestroySwapchainKHR");

        std::shared_ptr<LogicalDevice> pLogicalDevice = findLogicalDevice(device);
        if (!pLogicalDevice)
        {
            return;
        }

        auto found = swapchainMap.find(swapchain);
        if (found != swapchainMap.end() && found->second->pLogicalDevice == pLogicalDevice.get())
        {
            found->second->destroy();
            swapchainMap.erase(found);
        }
        l.unlock();

        pLogicalDevice->vkd.DestroySwapchainKHR(device, swapchain, pAllocator);
    }

    // Has to be called if the used depth image changed, globalLock has to be held
    void updateDepthImage(LogicalDevice* pLogicalDevice)
    {
        for (auto& it : swapchainMap)
        {
            LogicalSwapchain* pLogicalSwapchain = it.second.get();
            if (pLogicalSwapchain->pLogicalDevice != pLogicalDevice || pLogicalSwapchain->commandBuffersEffect.empty())
            {
                continue;
            }

            updateEffectCommandBuffers(pLogicalSwapchain);
        }
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkBasalt_CreateImage(VkDevice                     device,
                                                        const VkImageCreateInfo*     pCreateInfo,
                                                        const VkAllocationCallbacks* pAllocator,
                                                        VkImage*                     pImage)
    try
    {
        std::shared_ptr<LogicalDevice> pLogicalDevice = getLogicalDevice(device);
        if (!pLogicalDevice)
        {
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }

        if (!pLogicalDevice->passThrough && isDepthFormat(pCreateInfo->format) && pCreateInfo->samples == VK_SAMPLE_COUNT_1_BIT
            && ((pCreateInfo->usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) == VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT))
        {
            Logger::debug("detected depth image with format: " + convertToString(pCreateInfo->format));
            Logger::debug(std::to_string(pCreateInfo->extent.width) + "x" + std::to_string(pCreateInfo->extent.height));

            VkImageCreateInfo modifiedCreateInfo = *pCreateInfo;
            modifiedCreateInfo.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
            VkResult result = pLogicalDevice->vkd.CreateImage(device, &modifiedCreateInfo, pAllocator, pImage);
            if (result == VK_SUCCESS)
            {
                try
                {
                    scoped_lock l(globalLock);
                    // no exceptions after the first change, all of them need to have the same size
                    pLogicalDevice->depthImages.reserve(pLogicalDevice->depthImages.size() + 1);
                    pLogicalDevice->depthFormats.reserve(pLogicalDevice->depthFormats.size() + 1);
                    pLogicalDevice->depthImageViews.reserve(pLogicalDevice->depthImageViews.size() + 1);
                    pLogicalDevice->depthImages.push_back(*pImage);
                    pLogicalDevice->depthFormats.push_back(pCreateInfo->format);
                    pLogicalDevice->depthImageViews.push_back(VK_NULL_HANDLE);
                }
                catch (...)
                {
                    handleException("vkCreateImage");
                }
                return result;
            }
            Logger::debug("could not create a depth image that can be used by the effects: " + vkResultToString(result));
        }
        return pLogicalDevice->vkd.CreateImage(device, pCreateInfo, pAllocator, pImage);
    }
    catch (...)
    {
        return handleException("vkCreateImage");
    }

    VKAPI_ATTR VkResult VKAPI_CALL vkBasalt_BindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize memoryOffset)
    try
    {
        std::shared_ptr<LogicalDevice> pLogicalDevice = getLogicalDevice(device);
        if (!pLogicalDevice)
        {
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }

        VkResult result = pLogicalDevice->vkd.BindImageMemory(device, image, memory, memoryOffset);
        if (result != VK_SUCCESS)
        {
            return result;
        }

        try
        {
            scoped_lock l(globalLock);

            const size_t i =
                std::find(pLogicalDevice->depthImages.begin(), pLogicalDevice->depthImages.end(), image) - pLogicalDevice->depthImages.begin();
            if (i < pLogicalDevice->depthImages.size() && !pLogicalDevice->depthImageViews[i])
            {
                pLogicalDevice->depthImageViews[i] = createImageViews(
                    pLogicalDevice.get(), pLogicalDevice->depthFormats[i], {image}, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_DEPTH_BIT)[0];
                Logger::debug("created depth image view");

                if (findUsedDepthImage(pLogicalDevice.get()) == i)
                {
                    updateDepthImage(pLogicalDevice.get());
                }
            }
        }
        catch (const std::exception& e)
        {
            reportProblem(std::string("A depth image can not be used by the effects: ") + e.what());
        }
        return result;
    }
    catch (...)
    {
        return handleException("vkBindImageMemory");
    }

    VKAPI_ATTR void VKAPI_CALL vkBasalt_DestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks* pAllocator)
    {
        if (!image)
            return;

        std::shared_ptr<LogicalDevice> pLogicalDevice;
        {
            scoped_lock l(globalLock);

            pLogicalDevice = findLogicalDevice(device);
            if (!pLogicalDevice)
            {
                return;
            }

            const size_t i =
                std::find(pLogicalDevice->depthImages.begin(), pLogicalDevice->depthImages.end(), image) - pLogicalDevice->depthImages.begin();
            if (i < pLogicalDevice->depthImages.size())
            {
                const bool  wasUsed        = findUsedDepthImage(pLogicalDevice.get()) == i;
                VkImageView depthImageView = pLogicalDevice->depthImageViews[i];

                pLogicalDevice->depthImages.erase(pLogicalDevice->depthImages.begin() + i);
                pLogicalDevice->depthFormats.erase(pLogicalDevice->depthFormats.begin() + i);
                pLogicalDevice->depthImageViews.erase(pLogicalDevice->depthImageViews.begin() + i);

                if (wasUsed)
                {
                    updateDepthImage(pLogicalDevice.get());
                }
                pLogicalDevice->vkd.DestroyImageView(pLogicalDevice->device, depthImageView, nullptr);
            }
        }

        pLogicalDevice->vkd.DestroyImage(device, image, pAllocator);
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

            PFN_vkEnumerateDeviceExtensionProperties enumerateFunc = nullptr;
            {
                scoped_lock l(globalLock);
                if (auto found = instanceDispatchMap.find(GetKey(physicalDevice)); found != instanceDispatchMap.end())
                {
                    enumerateFunc = found->second.EnumerateDeviceExtensionProperties;
                }
            }
            return enumerateFunc ? enumerateFunc(physicalDevice, pLayerName, pPropertyCount, pProperties) : VK_ERROR_INITIALIZATION_FAILED;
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
    GETPROCADDR(DestroyDevice);

    // functions that are only needed to apply effects
#define INTERCEPT_EFFECT_CALLS \
    GETPROCADDR(CreateSwapchainKHR); \
    GETPROCADDR(GetSwapchainImagesKHR); \
    GETPROCADDR(QueuePresentKHR); \
    GETPROCADDR(DestroySwapchainKHR); \
\
    if (!std::strcmp(pName, "vkCreateImage") || !std::strcmp(pName, "vkDestroyImage") || !std::strcmp(pName, "vkBindImageMemory")) \
    { \
        if (vkBasalt::isDepthCaptureEnabled()) \
        { \
            GETPROCADDR(CreateImage); \
            GETPROCADDR(DestroyImage); \
            GETPROCADDR(BindImageMemory); \
        } \
    }

    VK_BASALT_EXPORT PFN_vkVoidFunction VKAPI_CALL vkBasalt_GetDeviceProcAddr(VkDevice device, const char* pName)
    {
        if (!pName)
        {
            return nullptr;
        }

        INTERCEPT_CALLS

        std::shared_ptr<vkBasalt::LogicalDevice> pLogicalDevice = vkBasalt::getLogicalDevice(device);

        // without effects the application doesn't need to go through our functions
        if (!pLogicalDevice || !pLogicalDevice->passThrough)
        {
            INTERCEPT_EFFECT_CALLS
        }

        return pLogicalDevice ? pLogicalDevice->vkd.GetDeviceProcAddr(device, pName) : nullptr;
    }

    VK_BASALT_EXPORT PFN_vkVoidFunction VKAPI_CALL vkBasalt_GetInstanceProcAddr(VkInstance instance, const char* pName)
    {
        if (!pName)
        {
            return nullptr;
        }

        INTERCEPT_CALLS
        INTERCEPT_EFFECT_CALLS

        if (!instance)
        {
            return nullptr;
        }

        PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
        {
            vkBasalt::scoped_lock l(vkBasalt::globalLock);
            if (auto found = vkBasalt::instanceDispatchMap.find(vkBasalt::GetKey(instance)); found != vkBasalt::instanceDispatchMap.end())
            {
                getInstanceProcAddr = found->second.GetInstanceProcAddr;
            }
        }
        PFN_vkVoidFunction next = getInstanceProcAddr ? getInstanceProcAddr(instance, pName) : nullptr;

        // only expose the functions of the surface extensions if they are available
        if (next && vkBasalt::isActivated())
        {
            GETPROCADDR(CreateXlibSurfaceKHR);
            GETPROCADDR(CreateXcbSurfaceKHR);
            GETPROCADDR(DestroySurfaceKHR);
        }
        return next;
    }

} // extern "C"
