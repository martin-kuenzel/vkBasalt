#ifndef CONFIG_FILE_HPP_INCLUDED
#define CONFIG_FILE_HPP_INCLUDED

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace vkBasalt
{
    struct ConfigLine
    {
        std::string key;
        std::string value;
        // Where the value is in the line, including its quotes and the whitespace around it
        bool   hasEquals  = false;
        size_t valueBegin = 0;
        size_t valueEnd   = 0;

        // Other lines are ignored
        bool isOption() const;
    };

    // The line must not contain the '\n'
    ConfigLine parseConfigLine(const std::string& line);

    // Changes the options in the content of a config file and leaves everything else as it is.
    // An option with an empty value is ignored when the file is read, so this is how to remove one.
    // Throws a std::runtime_error if a value can't be written in a way that it is read again.
    std::string setConfigOptions(const std::string& content, const std::map<std::string, std::string>& options);

    struct ConfigLocation
    {
        std::string fileName;                 // the loaded file, empty if there is none
        std::string userFileName;             // empty if it is unknown
        bool        overridesUserFile = true; // the loaded file is used even if there is a userFileName
        // They are never written
        std::vector<std::string> systemFileNames;
    };

    // Changes the options in the loaded file. If that isn't possible, the userFileName is created as a changed copy of it.
    // Returns the name of the written file, throws a std::runtime_error with the reason if it fails.
    std::string saveConfigFile(const ConfigLocation& location, const std::map<std::string, std::string>& options);
} // namespace vkBasalt

#endif // CONFIG_FILE_HPP_INCLUDED
