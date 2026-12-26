#include "notifier.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <unordered_set>
#include <utility>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "logger.hpp"

// Before glibc 2.34, these are in libdl. It is already loaded then, but linking to it would be required.
#pragma weak dladdr
#pragma weak dlopen

namespace vkBasalt
{
    namespace
    {
        constexpr size_t   maxPopups       = 3;   // one more points to the log if there are further problems
        constexpr size_t   maxMessageBytes = 500; // for the popup only, the log is never truncated
        constexpr unsigned helperTimeout   = 10;  // seconds
        constexpr size_t   childStackSize  = 64 * 1024;

        // Everything the children need, prepared before cloning since they must not allocate.
        struct Helper
        {
            // path and arguments, tried in order until one can be executed
            std::vector<std::pair<std::string, char* const*>> candidates;
            std::vector<char*>                                envp;
            char*                                             stackTop;
        };

        // Returns the length of the valid UTF-8 sequence at pos or 0
        size_t utf8Length(const std::string& text, size_t pos)
        {
            const unsigned char lead   = text[pos];
            const size_t        length = lead < 0x80 ? 1 : lead < 0xC0 ? 0 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : lead < 0xF8 ? 4 : 0;
            if (length < 2)
                return length;
            if (pos + length > text.size())
                return 0;

            uint32_t codePoint = lead & (0x7F >> length);
            for (size_t i = 1; i < length; i++)
            {
                const unsigned char next = text[pos + i];
                if ((next & 0xC0) != 0x80)
                    return 0;
                codePoint = codePoint << 6 | (next & 0x3F);
            }

            const uint32_t minimum = length == 2 ? 0x80 : length == 3 ? 0x800 : 0x10000;
            const bool     valid   = codePoint >= minimum && codePoint <= 0x10FFFF && (codePoint < 0xD800 || codePoint > 0xDFFF);
            return valid ? length : 0;
        }

        // Notification bodies are markup and have to be valid UTF-8. Quotes and backslashes are special for the helpers
        // (gdbus parses GVariant text, notify-send resolves escape sequences), so they become entities too.
        std::string toBody(const std::string& text)
        {
            std::string body;
            size_t      pos = 0;
            while (pos < text.size())
            {
                const size_t length = utf8Length(text, pos);
                if (pos + std::max<size_t>(length, 1) > maxMessageBytes)
                {
                    body += "...";
                    break;
                }

                const char c = text[pos];
                if (length == 0)
                    body += '?';
                else if (length > 1)
                    body.append(text, pos, length);
                else if (c == '&')
                    body += "&amp;";
                else if (c == '<')
                    body += "&lt;";
                else if (c == '>')
                    body += "&gt;";
                else if (c == '"')
                    body += "&quot;";
                else if (c == '\\')
                    body += "&#92;";
                else if (c != '\n' && (static_cast<unsigned char>(c) < 0x20 || c == 0x7F))
                    body += ' ';
                else
                    body += c;

                pos += std::max<size_t>(length, 1);
            }
            return body;
        }

        std::string getProgramName()
        {
            // unlike program_invocation_short_name, this is the name of the .exe for wine
            std::string   name;
            std::ifstream comm("/proc/self/comm");
            if (std::getline(comm, name) && !name.empty())
                return name;
            return program_invocation_short_name;
        }

        // Without a session bus the helpers could launch a new one that would stay around
        bool hasSessionBus()
        {
            const char* address = std::getenv("DBUS_SESSION_BUS_ADDRESS");
            if (address && *address)
                return true;
            const char* runtimeDir = std::getenv("XDG_RUNTIME_DIR");
            return runtimeDir && *runtimeDir && access((std::string(runtimeDir) + "/bus").c_str(), F_OK) == 0;
        }

        // The two functions below run in children that share the memory with the application,
        // only async-signal-safe functions are allowed.

        int runHelper(void* data)
        {
            const Helper& helper = *static_cast<const Helper*>(data);

            // The handlers of the application must not run here, so reset them before unblocking the signals
            struct sigaction defaultAction = {};
            defaultAction.sa_handler       = SIG_DFL;
            for (int signal = 1; signal < _NSIG; signal++)
                sigaction(signal, &defaultAction, nullptr);

            setsid();
            if (chdir("/") != 0)
                _exit(1);

#ifdef SYS_close_range
            const bool closed = syscall(SYS_close_range, 0u, ~0u, 0u) == 0;
#else
            const bool closed = false;
#endif
            if (!closed)
            {
                const long maxFd = std::min(sysconf(_SC_OPEN_MAX), 65536L);
                for (int fd = 0; fd < maxFd; fd++)
                    close(fd);
            }
            if (open("/dev/null", O_RDWR) != 0 || dup2(0, 1) != 1 || dup2(0, 2) != 2)
                _exit(1);

            // Survives the exec and terminates a hanging helper
            alarm(helperTimeout);

            sigset_t noSignals;
            sigemptyset(&noSignals);
            sigprocmask(SIG_SETMASK, &noSignals, nullptr);

            for (const auto& [path, argv] : helper.candidates)
                execve(path.c_str(), argv, helper.envp.data());
            _exit(127);
        }

        int runIntermediate(void* data)
        {
            clone(runHelper, static_cast<Helper*>(data)->stackTop - childStackSize, CLONE_VM | CLONE_VFORK, data);
            _exit(0);
        }

        // Like posix_spawn, but the application doesn't notice the new process: Because of the exit signal 0, no SIGCHLD is sent
        // and wait() ignores the child. As exec resets the exit signal, the helper has to be a grandchild that is adopted by init.
        // CLONE_VM | CLONE_VFORK avoids copying the page tables, and doesn't run pthread_atfork handlers.
        // Sandboxes like the one of chromium also make it fail gracefully, while they may kill the process for other flags.
        void spawn(Helper& helper)
        {
            std::vector<char> stacks(2 * childStackSize);
            helper.stackTop = stacks.data() + stacks.size();

            int cancelState;
            pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cancelState);
            sigset_t allSignals, oldSignals;
            sigfillset(&allSignals);
            pthread_sigmask(SIG_SETMASK, &allSignals, &oldSignals);

            const pid_t pid = clone(runIntermediate, helper.stackTop, CLONE_VM | CLONE_VFORK, &helper);
            if (pid > 0)
            {
                while (waitpid(pid, nullptr, __WCLONE) < 0 && errno == EINTR)
                {
                }
            }

            pthread_sigmask(SIG_SETMASK, &oldSignals, nullptr);
            pthread_setcancelstate(cancelState, nullptr);
        }

        std::vector<char*> toPointers(std::vector<std::string>& strings)
        {
            std::vector<char*> pointers;
            for (std::string& string : strings)
                pointers.push_back(string.data());
            pointers.push_back(nullptr);
            return pointers;
        }

        void showNotification(const std::string& message)
        {
            const char* notify = std::getenv("VKBASALT_NOTIFY");
            if (notify && std::strcmp(notify, "0") == 0)
                return;

            // null for setuid programs, they must not execute something from the PATH of the user
            const char* path = secure_getenv("PATH");
            if (!path || !hasSessionBus())
                return;

            const std::string body = toBody(getProgramName() + ": " + message);

            std::vector<std::string> notifySendArgs = {"notify-send", "--app-name=vkBasalt", "--icon=dialog-warning", "--", "vkBasalt", body};
            std::vector<std::string> gdbusArgs      = {"gdbus",
                                                       "call",
                                                       "--session",
                                                       "--dest=org.freedesktop.Notifications",
                                                       "--object-path=/org/freedesktop/Notifications",
                                                       "--method=org.freedesktop.Notifications.Notify",
                                                       "--",
                                                       "\"vkBasalt\"",
                                                       "uint32 0",
                                                       "\"dialog-warning\"",
                                                       "\"vkBasalt\"",
                                                       "\"" + body + "\"",
                                                       "@as []",
                                                       "@a{sv} {}",
                                                       "int32 -1"};
            // CHARSET makes glib treat the arguments as UTF-8 independent of the locale
            std::vector<std::string> environment = {"DISABLE_VKBASALT=1", "CHARSET=UTF-8"};
            for (char** variable = environ; variable && *variable; variable++)
            {
                // LD_PRELOAD and LD_LIBRARY_PATH are meant for the application and may break the helper
                const std::string entry = *variable;
                if (entry.rfind("LD_", 0) != 0 && entry.rfind("DISABLE_VKBASALT=", 0) != 0 && entry.rfind("CHARSET=", 0) != 0)
                    environment.push_back(entry);
            }

            const std::vector<char*> notifySendArgv = toPointers(notifySendArgs);
            const std::vector<char*> gdbusArgv      = toPointers(gdbusArgs);

            Helper helper;
            helper.envp = toPointers(environment);
            for (const auto& [name, argv] : {std::make_pair("/notify-send", notifySendArgv.data()), std::make_pair("/gdbus", gdbusArgv.data())})
            {
                const std::string directories = path;
                size_t            begin       = 0;
                while (begin < directories.size())
                {
                    const size_t end = std::min(directories.find(':', begin), directories.size());
                    // relative directories could contain anything
                    if (directories[begin] == '/')
                        helper.candidates.emplace_back(directories.substr(begin, end - begin) + name, argv);
                    begin = end + 1;
                }
            }

            spawn(helper);
        }

        struct State
        {
            std::mutex                      mutex;
            std::unordered_set<std::string> reported;
        };

        // The vulkan loader unloads layers together with the last instance. Many programs create several instances,
        // so without this everything would be reported again for each of them.
        void keepLoaded()
        {
            Dl_info info;
            if (dladdr && dlopen && dladdr(reinterpret_cast<void*>(&reportProblem), &info) && info.dli_fname)
                dlopen(info.dli_fname, RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE);
        }
    } // namespace

    void reportProblem(const std::string& message) noexcept
    {
        try
        {
            // never destroyed, since problems can still occur in static destructors
            static State& state = []() -> State& {
                keepLoaded();
                return *new State();
            }();

            size_t count;
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                if (!state.reported.insert(message).second)
                    return;
                count = state.reported.size();
            }

            Logger::err(message);

            if (count <= maxPopups)
                showNotification(message);
            else if (count == maxPopups + 1)
                showNotification("There are more problems, all of them are in the log. Set VKBASALT_LOG_FILE to write it to a file.");
        }
        catch (...)
        {
        }
    }
} // namespace vkBasalt
