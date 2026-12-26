#include "overlay_input_x11.hpp"

// has to be included before the X11 headers, because they define macros like "None"
#include "vulkan_include.hpp"

#include <X11/Xlib.h>
#include <xcb/xcb.h>

#include "vulkan/vulkan_xcb.h"
#include "vulkan/vulkan_xlib.h"

#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>

#include <unistd.h>

#include "input_grab.hpp"
#include "logger.hpp"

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

        // A forked process must neither close the connection of the game nor wait for threads that it doesn't have
        template<typename T>
        struct ProcessDeleter
        {
            void (*destroy)(T*);
            pid_t pid = getpid();

            void operator()(T* pointer) const
            {
                if (getpid() == pid)
                    destroy(pointer);
            }
        };

        xcb_connection_t* getConnection()
        {
            static std::unique_ptr<xcb_connection_t, ProcessDeleter<xcb_connection_t>> connection(nullptr, {&xcb_disconnect});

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

        // true if the pointer is on the window and not on something else that covers it
        bool isUnderPointer(xcb_connection_t* connection, xcb_window_t window, xcb_window_t root)
        {
            auto pointer = XCB_REPLY(xcb_query_pointer, connection, root);
            return pointer && pointer->child != XCB_NONE && isAncestor(connection, pointer->child, window);
        }

        bool hasFocus(xcb_connection_t* connection, xcb_window_t window, bool underPointer)
        {
            Reply<xcb_get_input_focus_reply_t> focus(xcb_get_input_focus_reply(connection, xcb_get_input_focus(connection), nullptr), &std::free);
            if (!focus)
                return true;
            if (focus->focus == XCB_NONE)
                return false;
            if (focus->focus == XCB_INPUT_FOCUS_POINTER_ROOT)
                return underPointer;

            // The focus is often on another window of the application, e.g. with Wine.
            // All windows of one client only differ in the bits of the mask.
            uint32_t clientMask = ~xcb_get_setup(connection)->resource_id_mask;
            if ((focus->focus & clientMask) == (window & clientMask))
                return true;

            return isAncestor(connection, focus->focus, window) || isAncestor(connection, window, focus->focus);
        }

        // Grabs the pointer and the keyboard, so that the X server doesn't send their events to the game.
        // The game is in the same process and might hang, therefore a thread releases the grabs if there are no more frames.
        class InputBlocker
        {
        public:
            ~InputBlocker()
            {
                stopWatchdog();
            }

            BlockResult update(xcb_window_t window, const PointerState* pPointer)
            {
                BlockResult       result;
                xcb_connection_t* connection = getConnection();
                if (!connection || !window)
                {
                    result.pointerLeaks = result.keyboardLeaks = pPointer != nullptr;
                    return result;
                }

                std::lock_guard<std::mutex> lock(mutex);
                if (!pPointer && pointer.window != window && keyboard.window != window)
                    return result;

                PointerState closedPointer;
                if (!pPointer)
                    closedPointer = getPointerStateX11(window);
                const PointerState& state = pPointer ? *pPointer : closedPointer;

                using Request = InputGrab::Request;

                // Alt+Tab and similar shortcuts of the window manager only work without a grab of someone else
                bool    available       = state.valid && state.focused && !state.shortcut;
                Request keyboardRequest = !available ? Request::Stop : pPointer ? Request::Block : Request::Finish;

                // Other windows should stay clickable, but dragging out of the window is fine
                InputGrab::Keys buttons        = getButtons(state);
                bool            usesPointer    = available && (state.underPointer || (pointer.grab.isHeld() && buttons.any()));
                Request         pointerRequest = usesPointer ? keyboardRequest : Request::Stop;

                updateDevice(connection, pointer, window, pointerRequest, buttons);
                updateDevice(connection, keyboard, window, keyboardRequest, getKeys(connection));

                result.pointerLeaks  = pointerRequest == Request::Block && !pointer.grab.isHeld();
                result.keyboardLeaks = keyboardRequest == Request::Block && !keyboard.grab.isHeld();
                readEvents(connection, result);
                return result;
            }

            void release(xcb_window_t window)
            {
                bool unused;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    for (Device* pDevice : {&pointer, &keyboard})
                    {
                        if (pDevice->window == window)
                            ungrab(*pDevice);
                    }
                    unused = !pointer.grab.isHeld() && !keyboard.grab.isHeld();
                }
                if (unused)
                    stopWatchdog();
            }

        private:
            using Clock = std::chrono::steady_clock;

            struct Device
            {
                bool              isKeyboard;
                InputGrab         grab;
                xcb_window_t      window = XCB_NONE; // that it is grabbed for, every window in the process would lose its events
                Clock::time_point lastUpdate;
            };

            static constexpr std::chrono::milliseconds timeout{1000};

            std::mutex              mutex; // for everything except the thread itself
            std::condition_variable condition;
            std::thread             watchdog;
            bool                    stopping = false;
            Device                  pointer{false};
            Device                  keyboard{true};

            static InputGrab::Keys getButtons(const PointerState& state)
            {
                return InputGrab::Keys(state.left | state.middle << 1 | state.right << 2);
            }

            static InputGrab::Keys getKeys(xcb_connection_t* connection)
            {
                InputGrab::Keys                 keys;
                Reply<xcb_query_keymap_reply_t> keymap(xcb_query_keymap_reply(connection, xcb_query_keymap(connection), nullptr), &std::free);
                for (size_t i = 0; keymap && i < keys.size(); i++)
                {
                    keys[i] = keymap->keys[i / 8] & (1 << (i % 8));
                }
                return keys;
            }

            void
            updateDevice(xcb_connection_t* connection, Device& device, xcb_window_t window, InputGrab::Request request, const InputGrab::Keys& down)
            {
                // The input is already blocked for another window
                if (device.window != XCB_NONE && device.window != window)
                    return;

                auto now          = Clock::now();
                device.lastUpdate = now;
                switch (device.grab.update(request, down, now))
                {
                    case InputGrab::Action::Keep: break;
                    case InputGrab::Action::Release: ungrab(device); break;
                    case InputGrab::Action::Grab:
                    {
                        bool wasHeld  = device.grab.isHeld();
                        bool held     = startWatchdog() && (device.isKeyboard ? grabKeyboard(connection, window) : grabPointer(connection, window));
                        device.window = held ? window : XCB_NONE;
                        device.grab.setHeld(held, now);

                        // The game might have got a press just before the grab
                        if (held && !wasHeld && (device.isKeyboard ? getKeys(connection) : getButtons(getPointerStateX11(window))).any())
                            ungrab(device);
                        break;
                    }
                }
            }

            static bool grabPointer(xcb_connection_t* connection, xcb_window_t window)
            {
                auto reply = XCB_REPLY(xcb_grab_pointer,
                                       connection,
                                       false,
                                       window,
                                       XCB_EVENT_MASK_BUTTON_PRESS,
                                       XCB_GRAB_MODE_ASYNC,
                                       XCB_GRAB_MODE_ASYNC,
                                       XCB_NONE,
                                       XCB_NONE,
                                       XCB_CURRENT_TIME);
                return reply && reply->status == XCB_GRAB_STATUS_SUCCESS;
            }

            static bool grabKeyboard(xcb_connection_t* connection, xcb_window_t window)
            {
                // With the window that has the focus the game doesn't get a FocusOut
                Reply<xcb_get_input_focus_reply_t> focus(xcb_get_input_focus_reply(connection, xcb_get_input_focus(connection), nullptr), &std::free);
                if (focus && focus->focus != XCB_NONE && focus->focus != XCB_INPUT_FOCUS_POINTER_ROOT)
                    window = focus->focus;

                auto reply = XCB_REPLY(xcb_grab_keyboard, connection, false, window, XCB_CURRENT_TIME, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
                return reply && reply->status == XCB_GRAB_STATUS_SUCCESS;
            }

            void ungrab(Device& device)
            {
                if (xcb_connection_t* connection = getConnection())
                {
                    if (device.isKeyboard)
                        xcb_ungrab_keyboard(connection, XCB_CURRENT_TIME);
                    else
                        xcb_ungrab_pointer(connection, XCB_CURRENT_TIME);
                    xcb_flush(connection);
                }
                device.window = XCB_NONE;
                device.grab.setHeld(false, Clock::now());
            }

            // The replies of this frame came after the events, so there is no need to read from the connection again
            static void readEvents(xcb_connection_t* connection, BlockResult& result)
            {
                while (xcb_generic_event_t* pEvent = xcb_poll_for_queued_event(connection))
                {
                    if ((pEvent->response_type & 0x7f) == XCB_BUTTON_PRESS)
                    {
                        switch (reinterpret_cast<xcb_button_press_event_t*>(pEvent)->detail)
                        {
                            case 4: result.wheelY += 1.0f; break;
                            case 5: result.wheelY -= 1.0f; break;
                            case 6: result.wheelX += 1.0f; break;
                            case 7: result.wheelX -= 1.0f; break;
                        }
                    }
                    std::free(pEvent);
                }
            }

            // Needs the mutex
            bool startWatchdog()
            {
                if (watchdog.joinable())
                    return true;

                // the signals are for the threads of the game
                sigset_t allSignals, oldSignals;
                sigfillset(&allSignals);
                pthread_sigmask(SIG_SETMASK, &allSignals, &oldSignals);
                stopping = false;
                try
                {
                    watchdog = std::thread(&InputBlocker::watch, this);
                }
                catch (const std::system_error&)
                {
                    Logger::err("can't create a thread, the input is not blocked");
                }
                pthread_sigmask(SIG_SETMASK, &oldSignals, nullptr);
                return watchdog.joinable();
            }

            void stopWatchdog()
            {
                if (!watchdog.joinable())
                    return;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    stopping = true;
                }
                condition.notify_one();
                watchdog.join();
            }

            void watch()
            {
                std::unique_lock<std::mutex> lock(mutex);
                while (!stopping)
                {
                    auto now = Clock::now();
                    for (Device* pDevice : {&pointer, &keyboard})
                    {
                        if (pDevice->grab.isHeld() && now - pDevice->lastUpdate >= timeout)
                        {
                            Logger::debug("no new frames, the game gets the input back");
                            ungrab(*pDevice);
                        }
                    }
                    condition.wait_for(lock, timeout / 4);
                }
            }
        };

        // Swapchains can be destroyed after the static variables, then this is null again
        InputBlocker* pBlocker = nullptr;

        InputBlocker* getBlocker()
        {
            // the blocker uses the connection, so the connection has to be created before and destroyed after it
            getConnection();
            struct Owner
            {
                std::unique_ptr<InputBlocker, ProcessDeleter<InputBlocker>> blocker{new InputBlocker(), {[](InputBlocker* p) { delete p; }}};

                Owner()
                {
                    pBlocker = blocker.get();
                }
                ~Owner()
                {
                    pBlocker = nullptr;
                }
            };
            static Owner owner;
            return pBlocker;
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

        state.x = float(pointer->win_x) / geometry->width;
        state.y = float(pointer->win_y) / geometry->height;

        bool inside        = state.x >= 0.0f && state.x < 1.0f && state.y >= 0.0f && state.y < 1.0f;
        state.underPointer = pointer->same_screen && inside && isUnderPointer(connection, window, pointer->root);
        state.focused      = hasFocus(connection, window, state.underPointer);
        state.shortcut     = pointer->mask & (XCB_MOD_MASK_1 | XCB_MOD_MASK_4);

        state.valid  = pointer->same_screen;
        state.left   = pointer->mask & XCB_BUTTON_MASK_1;
        state.middle = pointer->mask & XCB_BUTTON_MASK_2;
        state.right  = pointer->mask & XCB_BUTTON_MASK_3;
        return state;
    }

    BlockResult blockInputX11(uint32_t window, const PointerState* pPointer)
    {
        InputBlocker* pInputBlocker = pPointer ? getBlocker() : pBlocker;
        return pInputBlocker ? pInputBlocker->update(window, pPointer) : BlockResult();
    }

    void unblockInputX11(uint32_t window)
    {
        if (pBlocker)
            pBlocker->release(window);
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
