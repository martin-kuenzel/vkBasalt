#include "keyboard_input_x11.hpp"

#include "logger.hpp"
#include "notifier.hpp"

#include <X11/Xlib.h>
#include <X11/keysym.h>

#include <memory>
#include <functional>

#include <poll.h>
#include <unistd.h>
#include <cstring>

// Only available since libX11 1.7, the address is null for older versions
extern "C" __attribute__((weak)) void XSetIOErrorExitHandler(Display*, void (*)(Display*, void*), void*);

namespace vkBasalt
{
    uint32_t convertToKeySymX11(std::string key)
    {
        // TODO what if X11 isn't loaded?
        // 0 for invalid keys
        return (uint32_t) XStringToKeysym(key.c_str());
    }

    // Xlib exits the whole application if it notices a lost connection. Preventing that needs a global error handler,
    // which could conflict with the application, so check it before Xlib does.
    static bool isConnected(Display* display)
    {
        pollfd connection = {ConnectionNumber(display), POLLRDHUP, 0};
        return poll(&connection, 1, 0) <= 0 || !(connection.revents & (POLLRDHUP | POLLHUP | POLLERR | POLLNVAL));
    }

    bool isKeyPressedX11(uint32_t ks)
    {
        static int  usesX11        = -1;
        static bool connectionLost = false;

        static std::unique_ptr<Display, std::function<void(Display*)>> display;

        if (usesX11 < 0)
        {
            const char* disVar = getenv("DISPLAY");
            if (!disVar || !std::strcmp(disVar, ""))
            {
                usesX11 = 0;
                Logger::debug("no X11 support");
            }
            else
            {
                display = std::unique_ptr<Display, std::function<void(Display*)>>(XOpenDisplay(disVar), [](Display* d) { XCloseDisplay(d); });
                usesX11 = display ? 1 : 0;
                Logger::debug("X11 support");
                if (!display)
                {
                    reportProblem(std::string("The keys for the effects and the overlay do not work: no connection to the X server ") + disVar);
                }
                else if (&XSetIOErrorExitHandler)
                {
                    // Only affects our own connection, but is only called if the application replaced the default error handler
                    XSetIOErrorExitHandler(
                        display.get(), [](Display*, void* pConnectionLost) { *static_cast<bool*>(pConnectionLost) = true; }, &connectionLost);
                }
            }
        }

        if (!usesX11)
        {
            return false;
        }

        char    keys_return[32] = {};
        KeyCode kc2             = 0;

        connectionLost = connectionLost || !isConnected(display.get());
        if (!connectionLost)
        {
            XQueryKeymap(display.get(), keys_return);
        }
        if (!connectionLost)
        {
            kc2 = XKeysymToKeycode(display.get(), (KeySym) ks);
        }

        if (connectionLost)
        {
            // closing it would be an error too
            (void) display.release();
            Logger::warn("lost the connection to the X server");
            usesX11 = 0;
            return false;
        }

        return !!(keys_return[kc2 >> 3] & (1 << (kc2 & 7)));
    }

} // namespace vkBasalt
