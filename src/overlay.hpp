#ifndef OVERLAY_HPP_INCLUDED
#define OVERLAY_HPP_INCLUDED

#include <chrono>
#include <memory>
#include <vector>

#include "vulkan_include.hpp"

#include "config.hpp"
#include "effect_settings.hpp"
#include "effect_state.hpp"
#include "logical_device.hpp"
#include "overlay_renderer.hpp"

struct ImGuiContext;

namespace vkBasalt
{
    // The GUI to turn the effects on and off and to change their settings, every swapchain has its own
    class Overlay
    {
    public:
        // window is the X11 window of the swapchain or 0 if it is unknown
        // blockInput keeps the input away from the game while the overlay is open
        Overlay(LogicalDevice*       pLogicalDevice,
                VkFormat             viewFormat,
                VkExtent2D           imageExtent,
                std::vector<VkImage> images,
                uint32_t             window,
                bool                 blockInput);
        Overlay(const Overlay&)            = delete;
        Overlay& operator=(const Overlay&) = delete;
        ~Overlay();

        // Handles the input, applies it to the effectState and the config and draws the GUI. See OverlayRenderer::render
        // The effectSettings have the same index as the effects of the effectState and are empty if an effect isn't loaded.
        VkCommandBuffer draw(uint32_t                                       imageIndex,
                             EffectState&                                   effectState,
                             const std::vector<std::vector<EffectSetting>>& effectSettings,
                             Config&                                        config,
                             VkFence&                                       fence);

        // Has to be called when the overlay is shown again after it was hidden
        void show();

        // Has to be called instead of draw while the overlay is hidden
        void hide();

    private:
        VkExtent2D                            imageExtent;
        uint32_t                              window;
        ImGuiContext*                         pContext;
        std::unique_ptr<OverlayRenderer>      pRenderer;
        std::chrono::steady_clock::time_point lastFrame;
        bool                                  appearing = true;
        bool                                  blockInput;
        float                                 pointerLeakTime  = 0.0f; // how long the game gets the input although it shouldn't
        float                                 keyboardLeakTime = 0.0f;

        Config::SaveResult saveResult;
        bool               showSaveResult = false;
        float              footerWidth    = 0.0f;
        float              footerHeight   = 0.0f;
        char               jumpLetter     = 0; // scroll to the first shader that starts with it

        void updateInput();
        void buildEffect(size_t index, EffectState& effectState, const std::vector<EffectSetting>& settings, Config& config);
        void buildExtraEffects(EffectState& effectState, const std::vector<std::vector<EffectSetting>>& effectSettings, Config& config);
        void buildSaveButton(EffectState& effectState, Config& config);
        void buildWindow(EffectState& effectState, const std::vector<std::vector<EffectSetting>>& effectSettings, Config& config);
    };
} // namespace vkBasalt

#endif // OVERLAY_HPP_INCLUDED
