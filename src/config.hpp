#ifndef CONFIG_HPP_INCLUDED
#define CONFIG_HPP_INCLUDED
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <unordered_map>
#include <cstdlib>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>

#include "vulkan_include.hpp"

#include "config_file.hpp"

namespace vkBasalt
{
    class Config
    {
    public:
        Config();
        Config(const Config& other);

        template<typename T>
        T getOption(const std::string& option, const T& defaultValue = {})
        {
            T result = defaultValue;
            parseOption(option, result);
            return result;
        }

        // Replaces the value of the config file, but doesn't write it to the file
        void setOption(const std::string& option, const std::string& value);
        // Goes back to the value of the config file or the default if there is none
        void resetOption(const std::string& option);
        // All options that are set, with their current values
        std::map<std::string, std::string> getOptions() const;
        // The options that have another value than in the config file
        std::map<std::string, std::string> getChangedOptions() const;
        // Changes every time the value of an option changes
        uint64_t getRevision() const;

        struct SaveResult
        {
            std::string fileName; // the file that was written
            std::string error;    // empty if it worked
        };
        // Writes the changed options and the additional ones to the config file, their values are the ones of the config file afterwards.
        // A file that is also used by other programs isn't changed, see saveConfigFile.
        SaveResult save(const std::map<std::string, std::string>& additionalOptions);

        static std::string convertToOption(float value);

    private:
        std::unordered_map<std::string, std::string> options; // from the config file
        std::map<std::string, std::string>           changedOptions;
        std::set<std::string>                        savedOptions; // from the config file, but written there by save()
        ConfigLocation                               location;
        uint64_t                                     revision = 0;
        mutable std::mutex                           mutex; // vkGetInstanceProcAddr reads without the globalLock

        std::optional<std::string> findOption(const std::string& option) const;
        // The value of findOption can't be used. Shows it to the user if it was in the config file from the start.
        void reportInvalidValue(const std::string& option, const std::string& value, const std::string& expected) const;

        void readConfigLine(std::string line);
        void readConfigFile(std::ifstream& stream);

        void parseOption(const std::string& option, int32_t& result);
        void parseOption(const std::string& option, float& result);
        void parseOption(const std::string& option, bool& result);
        void parseOption(const std::string& option, std::string& result);
        void parseOption(const std::string& option, std::vector<std::string>& result);
    };
} // namespace vkBasalt

#endif // CONFIG_HPP_INCLUDED
