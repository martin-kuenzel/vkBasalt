#ifndef LOGGER_HPP_INCLUDED
#define LOGGER_HPP_INCLUDED

#include <array>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <memory>

namespace vkBasalt
{

    enum class LogLevel : uint32_t
    {
        Trace = 0,
        Debug = 1,
        Info  = 2,
        Warn  = 3,
        Error = 4,
        None  = 5,
    };

    class Logger
    {

    public:
        Logger();

        static void trace(const std::string& message);
        static void debug(const std::string& message);
        static void info(const std::string& message);
        static void warn(const std::string& message);
        static void err(const std::string& message);
        static void log(LogLevel level, const std::string& message);

        static LogLevel logLevel()
        {
            return s_instance.m_minLevel;
        }

    private:
        static Logger s_instance;

        const LogLevel m_minLevel;

        std::mutex m_mutex;

        // Never deleted, every message is flushed. This keeps the logger usable in static destructors.
        std::ostream* m_outStream = nullptr;

        void emitMsg(LogLevel level, const std::string& message) noexcept;

        bool openStream();

        static LogLevel getMinLogLevel();

        static std::string getFileName();
    };

} // namespace vkBasalt

#endif // LOGGER_HPP_INCLUDED
