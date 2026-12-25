#pragma once

#include <cstdint>

namespace vkBasalt
{
    struct PointerState
    {
        bool  valid   = false; // false if the position is unknown
        bool  focused = true;  // false if the input is meant for another window
        float x       = 0.0f;  // relative to the size of the window, 0.0 to 1.0
        float y       = 0.0f;
        bool  left    = false;
        bool  right   = false;
        bool  middle  = false;
    };

    // The window can be 0 if it is unknown
    PointerState getPointerStateX11(uint32_t window);

    // Return the window of a VkXlibSurfaceCreateInfoKHR or VkXcbSurfaceCreateInfoKHR
    uint32_t getXlibSurfaceWindow(const void* pCreateInfo);
    uint32_t getXcbSurfaceWindow(const void* pCreateInfo);
} // namespace vkBasalt
