#include "executable_name.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace vkBasalt
{
    namespace
    {
        // Arguments of wine can contain both kinds of paths
        std::string getFileName(const std::string& path)
        {
            size_t separator = path.find_last_of("/\\");
            return separator == std::string::npos ? path : path.substr(separator + 1);
        }

        bool isWindowsExecutable(const std::string& name)
        {
            // not std::tolower, it depends on the locale of the game
            std::string extension = name.size() > 4 ? name.substr(name.size() - 4) : "";
            std::transform(extension.begin(), extension.end(), extension.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; });
            return extension == ".exe";
        }
    } // namespace

    std::string findExecutableName(const std::string& path, const std::vector<std::string>& arguments, const std::string& comm)
    {
        std::string name = getFileName(path);

        // the kernel adds this if the file was replaced by an update while the program is running
        const std::string deleted = " (deleted)";
        if (name.ends_with(deleted))
            name.resize(name.size() - deleted.size());

        // wine, wine64, wine-preloader or wine64-preloader
        if (!name.starts_with("wine"))
            return name;

        for (const std::string& argument : arguments)
        {
            std::string argumentName = getFileName(argument);
            if (isWindowsExecutable(argumentName))
                return argumentName;
        }
        // only the second choice, it is limited to 15 characters and games can change it
        return isWindowsExecutable(comm) ? comm : name;
    }

    std::string getExecutableName()
    {
        std::error_code error;
        std::string     path = std::filesystem::read_symlink("/proc/self/exe", error).string();

        std::vector<std::string> arguments;
        std::ifstream            cmdline("/proc/self/cmdline", std::ios::binary);
        for (std::string argument; std::getline(cmdline, argument, '\0');)
        {
            arguments.push_back(argument);
        }

        std::string   comm;
        std::ifstream commFile("/proc/self/comm");
        std::getline(commFile, comm);

        return findExecutableName(path, arguments, comm);
    }
} // namespace vkBasalt
