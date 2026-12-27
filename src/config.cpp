#include "config.hpp"
#include "config_paths.hpp"

#include <array>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <system_error>

#include "executable_name.hpp"
#include "logger.hpp"
#include "notifier.hpp"

namespace vkBasalt
{
    namespace
    {
        // Returns an empty string if the directory is unknown
        std::string getUserDirectory(const char* xdgVariable, const std::string& homeDirectory)
        {
            const char* xdgEnv  = std::getenv(xdgVariable);
            const char* homeEnv = std::getenv("HOME");

            std::string directory;
            if (xdgEnv && *xdgEnv)
                directory = xdgEnv;
            else if (homeEnv && *homeEnv)
                directory = homeEnv + homeDirectory;
            else
                return "";

            std::error_code error;
            return std::filesystem::absolute(directory + "/vkBasalt/", error).string();
        }

        // The path of a shader can have the same name as one of its variables, see EffectCatalog
        bool isPath(const std::string& value)
        {
            return value.find('/') != std::string::npos || value.ends_with(".fx");
        }
    } // namespace

    Config::Config()
    {
        // Custom config file path
        const char* tmpConfEnv       = std::getenv("VKBASALT_CONFIG_FILE");
        std::string customConfigFile = tmpConfEnv ? std::string(tmpConfEnv) : "";

        // User config file path
        std::string userDataDirectory   = getUserDirectory("XDG_DATA_HOME", "/.local/share");
        std::string userConfigDirectory = getUserDirectory("XDG_CONFIG_HOME", "/.config");
        std::string userConfigFile      = userDataDirectory.empty() ? "" : userDataDirectory + "vkBasalt.conf";
        std::string userXdgConfigFile   = userConfigDirectory.empty() ? "" : userConfigDirectory + "vkBasalt.conf";

        // Config file for this program only, it is created by save()
        std::string executableName = getExecutableName();
        std::string profileFile =
            userConfigDirectory.empty() || executableName.empty() ? "" : userConfigDirectory + "profiles/" + executableName + ".conf";

        // Allowed config paths
        const std::array<std::string, 8> configPath = {
            customConfigFile,                                    // custom config (VKBASALT_CONFIG_FILE=/path/to/vkBasalt.conf)
            "vkBasalt.conf",                                     // per game config
            profileFile,                                         // profile of the executable
            userXdgConfigFile,                                   // user-global config
            userConfigFile,                                      // legacy default config
            std::string(SYSCONFDIR) + "/vkBasalt.conf",          // system-wide config
            std::string(SYSCONFDIR) + "/vkBasalt/vkBasalt.conf", // system-wide config (alternative)
            std::string(DATADIR) + "/vkBasalt/vkBasalt.conf",    // legacy system-wide config
        };
        constexpr size_t profileIndex = 2;

        location.profileName      = profileFile;
        location.overridesProfile = false;
        location.systemFileNames  = {configPath[5], configPath[6], configPath[7]};

        for (size_t i = 0; i < configPath.size(); i++)
        {
            const std::string& cFile = configPath[i];
            if (cFile.empty())
                continue;

            // directories can be opened, but the first read fails
            std::error_code error;
            std::ifstream   configFile(cFile);
            if (configFile.is_open())
                configFile.peek();
            if (!configFile.is_open() || configFile.bad())
            {
                if (cFile == customConfigFile || std::filesystem::exists(cFile, error))
                    reportProblem("could not read the config file \"" + cFile + "\"");
                continue;
            }

            Logger::info("config file: " + cFile);
            // the game might change its working directory
            location.fileName         = std::filesystem::absolute(cFile, error).string();
            location.overridesProfile = i <= profileIndex;
            readConfigFile(configFile);
            return;
        }

        Logger::info("no config file found, using the defaults");
    }

    Config::Config(const Config& other)
    {
        std::lock_guard<std::mutex> lock(other.mutex);
        this->options        = other.options;
        this->changedOptions = other.changedOptions;
        this->savedOptions   = other.savedOptions;
        this->location       = other.location;
        this->revision       = other.revision;
    }

    void Config::setOption(const std::string& option, const std::string& value)
    {
        std::lock_guard<std::mutex> lock(mutex);

        auto original = options.find(option);
        if (original != options.end() && original->second == value)
        {
            if (changedOptions.erase(option))
                revision++;
            return;
        }

        auto [changed, inserted] = changedOptions.try_emplace(option, value);
        if (inserted || changed->second != value)
        {
            changed->second = value;
            revision++;
        }
    }

    void Config::resetOption(const std::string& option)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (changedOptions.erase(option))
            revision++;
    }

    std::map<std::string, std::string> Config::getOptions() const
    {
        std::lock_guard<std::mutex>        lock(mutex);
        std::map<std::string, std::string> result = changedOptions;
        result.insert(options.begin(), options.end());
        return result;
    }

    std::map<std::string, std::string> Config::getChangedOptions() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return changedOptions;
    }

    uint64_t Config::getRevision() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return revision;
    }

    Config::SaveResult Config::save(const std::map<std::string, std::string>& additionalOptions)
    {
        SaveResult result;
        try
        {
            std::map<std::string, std::string> newOptions = getChangedOptions();
            newOptions.insert(additionalOptions.begin(), additionalOptions.end());

            result.fileName = saveConfigFile(location, newOptions);
            Logger::info("saved the config file: " + result.fileName);

            std::lock_guard<std::mutex> lock(mutex);
            // A new profile is the one that gets loaded next time
            if (location.fileName != result.fileName)
            {
                location.fileName         = result.fileName;
                location.overridesProfile = true;
            }
            for (const auto& [option, value] : newOptions)
            {
                savedOptions.insert(option);
                changedOptions.erase(option);
                if (value.empty())
                    options.erase(option);
                else
                    options[option] = value;
            }
        }
        catch (const std::exception& e)
        {
            result.error = e.what();
            Logger::err("could not save the config file: " + result.error);
        }
        return result;
    }

    std::string Config::convertToOption(float value)
    {
        // the shortest representation that is still exact
        for (int precision = std::numeric_limits<float>::digits10;; precision++)
        {
            std::stringstream ss;
            ss.imbue(std::locale("C"));
            ss << std::setprecision(precision) << value;
            std::string result = ss.str();

            float parsed = 0.0f;
            ss >> parsed;
            if (parsed == value || precision >= std::numeric_limits<float>::max_digits10)
                return result;
        }
    }

    std::optional<std::string> Config::findOption(const std::string& option) const
    {
        std::lock_guard<std::mutex> lock(mutex);

        auto changed = changedOptions.find(option);
        if (changed != changedOptions.end())
            return changed->second;

        auto found = options.find(option);
        if (found != options.end())
            return found->second;

        return std::nullopt;
    }

    void Config::reportInvalidValue(const std::string& option, const std::string& value, const std::string& expected) const
    {
        std::string message =
            "invalid value \"" + value + "\" for the option " + option + ", it has to be " + expected + ". Using the default instead.";

        // The user can only correct what is in the config file. The overlay sets valid values, but they
        // are invalid for another shader if it has a variable with the same name and a different type.
        bool isFromFile;
        {
            std::lock_guard<std::mutex> lock(mutex);
            isFromFile = !changedOptions.contains(option) && !savedOptions.contains(option);
        }
        if (isFromFile && !isPath(value))
            reportProblem(message);
        else
            Logger::warn(message);
    }

    void Config::readConfigFile(std::ifstream& stream)
    {
        std::string line;

        while (std::getline(stream, line))
        {
            readConfigLine(line);
        }
    }

    void Config::readConfigLine(std::string line)
    {
        // files with Windows line endings
        if (!line.empty() && line.back() == '\r')
            line.pop_back();

        ConfigLine parsed = parseConfigLine(line);
        if (parsed.isOption())
        {
            Logger::info(parsed.key + " = " + parsed.value);
            options[parsed.key] = parsed.value;
        }
    }

    void Config::parseOption(const std::string& option, int32_t& result)
    {
        if (auto found = findOption(option))
        {
            try
            {
                result = std::stoi(*found);
            }
            catch (...)
            {
                reportInvalidValue(option, *found, "an integer");
            }
        }
    }

    void Config::parseOption(const std::string& option, float& result)
    {
        if (auto found = findOption(option))
        {
            // TODO find a better float parsing way, std::stof has locale issues
            std::stringstream ss(*found);
            ss.imbue(std::locale("C"));
            float value;
            ss >> value;

            bool failed = ss.fail();

            std::string rest;
            ss >> rest;
            if (failed || (!rest.empty() && rest != "f"))
            {
                reportInvalidValue(option, *found, "a number");
            }
            else
            {
                result = value;
            }
        }
    }

    void Config::parseOption(const std::string& option, bool& result)
    {
        if (auto found = findOption(option))
        {
            if (*found == "True" || *found == "true" || *found == "1")
            {
                result = true;
            }
            else if (*found == "False" || *found == "false" || *found == "0")
            {
                result = false;
            }
            else
            {
                reportInvalidValue(option, *found, "true or false");
            }
        }
    }

    void Config::parseOption(const std::string& option, std::string& result)
    {
        if (auto found = findOption(option))
        {
            result = *found;
        }
    }

    void Config::parseOption(const std::string& option, std::vector<std::string>& result)
    {
        if (auto found = findOption(option))
        {
            result = {};
            std::stringstream stringStream(*found);
            std::string       newString;
            while (getline(stringStream, newString, ':'))
            {
                result.push_back(newString);
            }
        }
    }
} // namespace vkBasalt
