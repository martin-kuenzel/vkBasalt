#include "overlay_input_x11.hpp"

// has to be included before the X11 headers, because they define macros like "None"
#include "vulkan_include.hpp"

#include <X11/Xlib.h>
#include <xcb/xcb.h>

#include "vulkan/vulkan_xcb.h"
#include "vulkan/vulkan_xlib.h"

#include <cstdlib>
#include <memory>

namespace vkBasalt
{
    namespace
    {
        // XCB instead of Xlib, since the window can disappear at any time. Errors of Xlib go to
        // a process wide handler that exits by default, with XCB there is just no reply.
        template<typename T>
        using Reply = std::unique_ptr<T, decltype(&std::free)>;

#define XCB_REPLY(request, connection, ...) \
    Reply<request##_reply_t>(request##_reply(connection, request(connection, __VA_ARGS__), nullptr), &std::free)

        xcb_connection_t* getConnection()
        {
            static std::unique_ptr<xcb_connection_t, decltype(&xcb_disconnect)> connection(nullptr, &xcb_disconnect);

            static bool initialized = false;
            if (!initialized)
            {
                initialized         = true;
                const char* display = std::getenv("DISPLAY");
                if (display && *display)
                    connection.reset(xcb_connect(display, nullptr));
            }

            // is also true if the connection got lost
            if (!connection || xcb_connection_has_error(connection.get()))
                return nullptr;
            return connection.get();
        }

        bool isAncestor(xcb_connection_t* connection, xcb_window_t ancestor, xcb_window_t window)
        {
            while (window != XCB_NONE)
            {
                if (window == ancestor)
                    return true;
                auto tree = XCB_REPLY(xcb_query_tree, connection, window);
                // the root window is an ancestor of everything, so it says nothing about the focus
                if (!tree || tree->parent == tree->root)
                    return false;
                window = tree->parent;
            }
            return false;
        }

        bool hasFocus(xcb_connection_t* connection, xcb_window_t window)
        {
            Reply<xcb_get_input_focus_reply_t> focus(xcb_get_input_focus_reply(connection, xcb_get_input_focus(connection), nullptr), &std::free);
            if (!focus)
                return true;
            if (focus->focus == XCB_NONE)
                return false;
            if (focus->focus == XCB_INPUT_FOCUS_POINTER_ROOT)
                return true;

            // The focus is often on another window of the application, e.g. with Wine.
            // All windows of one client only differ in the bits of the mask.
            uint32_t clientMask = ~xcb_get_setup(connection)->resource_id_mask;
            if ((focus->focus & clientMask) == (window & clientMask))
                return true;

            return isAncestor(connection, focus->focus, window) || isAncestor(connection, window, focus->focus);
        }
    } // namespace

    PointerState getPointerStateX11(uint32_t window)
    {
        PointerState state;

        xcb_connection_t* connection = getConnection();
        if (!connection || !window)
            return state;

        auto geometry = XCB_REPLY(xcb_get_geometry, connection, window);
        auto pointer  = XCB_REPLY(xcb_query_pointer, connection, window);
        if (!geometry || !pointer || !geometry->width || !geometry->height)
            return state;

        state.focused = hasFocus(connection, window);
        state.valid   = pointer->same_screen;
        state.x       = float(pointer->win_x) / geometry->width;
        state.y       = float(pointer->win_y) / geometry->height;
        state.left    = pointer->mask & XCB_BUTTON_MASK_1;
        state.middle  = pointer->mask & XCB_BUTTON_MASK_2;
        state.right   = pointer->mask & XCB_BUTTON_MASK_3;
        return state;
    }

    uint32_t getXlibSurfaceWindow(const void* pCreateInfo)
    {
        return static_cast<const VkXlibSurfaceCreateInfoKHR*>(pCreateInfo)->window;
    }

    uint32_t getXcbSurfaceWindow(const void* pCreateInfo)
    {
        return static_cast<const VkXcbSurfaceCreateInfoKHR*>(pCreateInfo)->window;
    }
} // namespace vkBasalt
