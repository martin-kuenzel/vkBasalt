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

        bool underPointer = false; // false if the pointer is outside or on another window that covers this one
        bool shortcut     = false; // Alt or Super are held
    };

    struct BlockResult
    {
        // true if it should be blocked but isn't
        bool pointerLeaks  = false;
        bool keyboardLeaks = false;
        // steps of the mouse wheel since the last call, only known while the pointer is blocked
        float wheelX = 0.0f;
        float wheelY = 0.0f;
    };

    // The window can be 0 if it is unknown
    PointerState getPointerStateX11(uint32_t window);

    // Keeps mouse and keyboard away from the game while its window is used for the overlay.
    // Has to be called every frame, after the overlay got closed with nullptr. Without a call for a second the game gets the input back.
    BlockResult blockInputX11(uint32_t window, const PointerState* pPointer);

    // Gives the input back if it is blocked for this window
    void unblockInputX11(uint32_t window);

    // Return the window of a VkXlibSurfaceCreateInfoKHR or VkXcbSurfaceCreateInfoKHR
    uint32_t getXlibSurfaceWindow(const void* pCreateInfo);
    uint32_t getXcbSurfaceWindow(const void* pCreateInfo);
} // namespace vkBasalt
