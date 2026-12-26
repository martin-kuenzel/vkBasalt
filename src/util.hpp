#ifndef UTIL_HPP_INCLUDED
#define UTIL_HPP_INCLUDED

#include <string>
#include <sstream>
#include <utility>
#include <vector>

namespace vkBasalt
{
    void addUniqueCString(std::vector<const char*>& stringVector, const char* addString);

    enum class Color
    {
        defaultColor,

        black,
        red,
        green,
        yellow,
        blue,
        magenta,
        cyan,
        white
    };

    void outputInColor(std::string output, Color foreground = Color::defaultColor, Color background = Color::defaultColor);

    template<typename T>
    std::string convertToString(T object)
    {
        std::stringstream ss;
        ss << object;
        return ss.str();
    }

    // Runs the given function at the end of the scope, no matter how it is left
    template<typename F>
    class ScopeGuard
    {
    public:
        explicit ScopeGuard(F function) : function(std::move(function))
        {
        }
        ScopeGuard(const ScopeGuard&)            = delete;
        ScopeGuard& operator=(const ScopeGuard&) = delete;
        ~ScopeGuard()
        {
            function();
        }

    private:
        F function;
    };
} // namespace vkBasalt

#endif // UTIL_HPP_INCLUDED
