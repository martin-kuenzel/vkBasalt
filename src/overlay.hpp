#ifndef OVERLAY_HPP_INCLUDED
#define OVERLAY_HPP_INCLUDED

#include <chrono>
#include <memory>
#include <vector>

#include "vulkan_include.hpp"

#include "effect_state.hpp"
#include "logical_device.hpp"
#include "overlay_renderer.hpp"

struct ImGuiContext;

namespace vkBasalt
{
    // The GUI to turn the effects on and off, every swapchain has its own
    class Overlay
    {
    public:
        // window is the X11 window of the swapchain or 0 if it is unknown
        Overlay(LogicalDevice* pLogicalDevice, VkFormat format, VkExtent2D imageExtent, std::vector<VkImage> images, uint32_t window);
        Overlay(const Overlay&)            = delete;
        Overlay& operator=(const Overlay&) = delete;
        ~Overlay();

        // Handles the input, applies it to the effectState and draws the GUI. See OverlayRenderer::render
        VkCommandBuffer draw(uint32_t imageIndex, EffectState& effectState, VkFence& fence);

        // Has to be called when the overlay is shown again after it was hidden
        void show();

    private:
        VkExtent2D                            imageExtent;
        uint32_t                              window;
        ImGuiContext*                         pContext;
        std::unique_ptr<OverlayRenderer>      pRenderer;
        std::chrono::steady_clock::time_point lastFrame;
        bool                                  appearing = true;

        void updateInput();
        void buildWindow(EffectState& effectState);
    };
} // namespace vkBasalt

#endif // OVERLAY_HPP_INCLUDED
