#ifndef INPUT_GRAB_HPP_INCLUDED
#define INPUT_GRAB_HPP_INCLUDED

#include <bitset>
#include <chrono>

namespace vkBasalt
{
    // Decides when the pointer or the keyboard is grabbed, so that the game neither misses a release nor gets half of a press.
    // Knows nothing about X11, the caller has to do what update returns.
    class InputGrab
    {
    public:
        using TimePoint = std::chrono::steady_clock::time_point;
        using Keys      = std::bitset<256>; // the keys or buttons that are down

        enum class Request
        {
            Block,  // keep the input away from the game
            Finish, // the overlay got closed, stop as soon as the game doesn't notice the keys that closed it
            Stop    // stop now, someone else needs the input
        };

        enum class Action
        {
            Keep,
            Grab, // has to be answered with setHeld
            Release
        };

        static constexpr std::chrono::milliseconds retryInterval{100};
        static constexpr std::chrono::milliseconds confirmInterval{250};
        static constexpr std::chrono::milliseconds finishTimeout{1000};

        Action update(Request request, const Keys& down, TimePoint now);
        void   setHeld(bool held, TimePoint now);
        bool   isHeld() const;

    private:
        bool      held      = false;
        bool      finishing = false;
        Keys      finishKeys; // were down when the overlay got closed
        TimePoint finishStart;
        TimePoint nextAttempt;
    };
} // namespace vkBasalt

#endif // INPUT_GRAB_HPP_INCLUDED
