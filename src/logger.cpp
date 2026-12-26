#include "logger.hpp"

#include <cstdlib>

#include <sstream>

#include "notifier.hpp"

namespace vkBasalt
{

    Logger::Logger() : m_minLevel(getMinLogLevel())
    {
    }

    void Logger::trace(const std::string& message)
    {
        s_instance.emitMsg(LogLevel::Trace, message);
    }

    void Logger::debug(const std::string& message)
    {
        s_instance.emitMsg(LogLevel::Debug, message);
    }

    void Logger::info(const std::string& message)
    {
        s_instance.emitMsg(LogLevel::Info, message);
    }

    void Logger::warn(const std::string& message)
    {
        s_instance.emitMsg(LogLevel::Warn, message);
    }

    void Logger::err(const std::string& message)
    {
        s_instance.emitMsg(LogLevel::Error, message);
    }

    void Logger::log(LogLevel level, const std::string& message)
    {
        s_instance.emitMsg(level, message);
    }

    void Logger::emitMsg(LogLevel level, const std::string& message) noexcept
    {
        if (level < m_minLevel)
            return;

        try
        {
            bool openFailed = false;
            {
                std::lock_guard<std::mutex> lock(m_mutex);

                // Opened with the first message, so that programs without any messages don't truncate the log of others
                if (!m_outStream)
                    openFailed = !openStream();

                static constexpr std::array<const char*, 5> s_prefixes = {
                    {"vkBasalt trace: ", "vkBasalt debug: ", "vkBasalt info:  ", "vkBasalt warn:  ", "vkBasalt err:   "}};

                const char* prefix = s_prefixes.at(static_cast<uint32_t>(level));

                std::stringstream stream(message);
                std::string       line;

                while (std::getline(stream, line, '\n'))
                {
                    *m_outStream << prefix << line << std::endl;
                }
            }

            // Logs again, so this has to happen without the lock
            if (openFailed)
                reportProblem("could not open the log file \"" + getFileName() + "\", using stderr instead");
        }
        catch (...)
        {
        }
    }

    bool Logger::openStream()
    {
        const std::string filename = getFileName();
        if (filename == "stdout")
        {
            m_outStream = &std::cout;
        }
        else if (filename == "stderr")
        {
            m_outStream = &std::cerr;
        }
        else
        {
            auto file = std::make_unique<std::ofstream>(filename);
            if (!file->is_open())
            {
                m_outStream = &std::cerr;
                return false;
            }
            m_outStream = file.release();
        }
        return true;
    }

    LogLevel Logger::getMinLogLevel()
    {
        const std::array<std::pair<const char*, LogLevel>, 6> logLevels = {{
            {"trace", LogLevel::Trace},
            {"debug", LogLevel::Debug},
            {"info", LogLevel::Info},
            {"warn", LogLevel::Warn},
            {"error", LogLevel::Error},
            {"none", LogLevel::None},
        }};

        const char* envVar = getenv("VKBASALT_LOG_LEVEL");

        const std::string logLevelStr = envVar ? envVar : "";

        for (const auto& pair : logLevels)
        {
            if (logLevelStr == pair.first)
                return pair.second;
        }

        return LogLevel::Warn;
    }

    std::string Logger::getFileName()
    {
        const char* envVar = getenv("VKBASALT_LOG_FILE");

        std::string filename = envVar ? envVar : "";

        if (filename.empty())
        {
            filename = "stderr";
        }

        return filename;
    }

} // namespace vkBasalt
