#ifndef EXECUTABLE_NAME_HPP_INCLUDED
#define EXECUTABLE_NAME_HPP_INCLUDED

#include <string>
#include <vector>

namespace vkBasalt
{
    // The file name of the program without its directory. For Windows programs it is the one of the .exe and not of wine.
    // path is the target of /proc/self/exe, arguments the content of /proc/self/cmdline and comm the one of /proc/self/comm
    std::string findExecutableName(const std::string& path, const std::vector<std::string>& arguments, const std::string& comm);

    // The name for this process, empty if it is unknown
    std::string getExecutableName();
} // namespace vkBasalt

#endif // EXECUTABLE_NAME_HPP_INCLUDED
