#include "input_grab.hpp"

namespace vkBasalt
{
    InputGrab::Action InputGrab::update(Request request, const Keys& down, TimePoint now)
    {
        if (request == Request::Block)
        {
            finishing = false;
            // The game has seen the press of everything that is down, so it has to see the release too.
            // A grab can end without notice, e.g. if the window gets unmapped, so an existing one is repeated from time to time.
            return down.none() && now >= nextAttempt ? Action::Grab : Action::Keep;
        }

        if (!held)
            return Action::Keep;

        if (request == Request::Finish)
        {
            if (!finishing)
            {
                finishing   = true;
                finishKeys  = down;
                finishStart = now;
            }
            finishKeys &= down;
            if (finishKeys.any() && now - finishStart < finishTimeout)
                return Action::Keep;
        }

        return Action::Release;
    }

    void InputGrab::setHeld(bool held, TimePoint now)
    {
        bool failed = !held && !this->held;
        this->held  = held;
        finishing   = false;
        nextAttempt = held ? now + confirmInterval : failed ? now + retryInterval : now;
    }

    bool InputGrab::isHeld() const
    {
        return held;
    }
} // namespace vkBasalt
