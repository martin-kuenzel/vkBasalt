#ifndef NOTIFIER_HPP_INCLUDED
#define NOTIFIER_HPP_INCLUDED

#include <string>

namespace vkBasalt
{
    // Tells the user about a problem that keeps vkBasalt from working as configured.
    // Always logs an error, and additionally shows a desktop notification if possible.
    // Every distinct message is reported only once per process.
    // Never throws, never blocks and never influences the application. Safe to call with globalLock held.
    void reportProblem(const std::string& message) noexcept;
} // namespace vkBasalt

#endif // NOTIFIER_HPP_INCLUDED
