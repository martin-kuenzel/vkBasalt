#include "input_grab.hpp"

#include <cstdlib>
#include <iostream>

#define CHECK(condition) \
    if (!(condition)) \
    { \
        std::cerr << __FILE__ << ":" << __LINE__ << ": " << #condition << std::endl; \
        std::exit(1); \
    }

using vkBasalt::InputGrab;
using Request = InputGrab::Request;
using Action  = InputGrab::Action;
using namespace std::chrono_literals;

int main()
{
    const InputGrab::Keys none;
    InputGrab::Keys       end, w;
    end.set(115);
    w.set(25);

    InputGrab::TimePoint now{1h};
    InputGrab            grab;

    // nothing to release
    CHECK(grab.update(Request::Finish, none, now) == Action::Keep);
    CHECK(grab.update(Request::Stop, none, now) == Action::Keep);

    // the game has to see the release of the key that opened the overlay
    CHECK(grab.update(Request::Block, end, now) == Action::Keep);
    CHECK(grab.update(Request::Block, none, now) == Action::Grab);

    // a failed attempt is not repeated every frame
    grab.setHeld(false, now);
    CHECK(!grab.isHeld());
    CHECK(grab.update(Request::Block, none, now + 1ms) == Action::Keep);
    now += InputGrab::retryInterval;
    CHECK(grab.update(Request::Block, none, now) == Action::Grab);
    grab.setHeld(true, now);
    CHECK(grab.isHeld());

    // confirmed from time to time, but not while a key is down
    CHECK(grab.update(Request::Block, none, now + 1ms) == Action::Keep);
    now += InputGrab::confirmInterval;
    CHECK(grab.update(Request::Block, w, now) == Action::Keep);
    CHECK(grab.update(Request::Block, none, now) == Action::Grab);
    grab.setHeld(true, now);

    // the release of the key that closed the overlay doesn't reach the game, other keys pressed later don't matter
    CHECK(grab.update(Request::Finish, end, now) == Action::Keep);
    CHECK(grab.update(Request::Finish, end | w, now + 1ms) == Action::Keep);
    CHECK(grab.update(Request::Finish, w, now + 2ms) == Action::Release);
    grab.setHeld(false, now);

    // after a normal release it can be grabbed again immediately
    CHECK(grab.update(Request::Block, none, now) == Action::Grab);
    grab.setHeld(true, now);

    // opened again before it was released
    CHECK(grab.update(Request::Finish, end, now) == Action::Keep);
    CHECK(grab.update(Request::Block, end, now) == Action::Keep);
    CHECK(grab.isHeld());
    CHECK(grab.update(Request::Finish, w, now) == Action::Keep);

    // a key that is held forever doesn't keep the input forever
    CHECK(grab.update(Request::Finish, w, now + InputGrab::finishTimeout) == Action::Release);

    // e.g. focus loss doesn't wait for anything
    CHECK(grab.update(Request::Stop, w, now) == Action::Release);
    return 0;
}
