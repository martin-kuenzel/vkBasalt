#include "effect_state.hpp"

#include <cstdlib>
#include <iostream>

#define CHECK(condition) \
    if (!(condition)) \
    { \
        std::cerr << __FILE__ << ":" << __LINE__ << ": " << #condition << std::endl; \
        std::exit(1); \
    }

using vkBasalt::EffectState;

int main()
{
    // the same effect can be used more than once
    EffectState state({"smaa", "cas", "smaa", "lut"}, {"smaa", "unknown"}, true);
    CHECK(state.count() == 4);
    CHECK(state.getName(1) == "cas");
    CHECK(!state.isEnabled(0) && state.isEnabled(1) && !state.isEnabled(2) && state.isEnabled(3));
    CHECK(state.shouldApply());

    // entries with the same name are switched independently
    uint64_t revision = state.getRevision();
    state.setEnabled(0, true);
    CHECK(state.isEnabled(0) && !state.isEnabled(2));
    CHECK(state.getRevision() != revision);

    // no change, no new revision
    revision = state.getRevision();
    state.setEnabled(0, true);
    CHECK(state.getRevision() == revision);

    // the main switch keeps the selection
    state.setActive(false);
    CHECK(!state.shouldApply());
    CHECK(state.isEnabled(0) && !state.isEnabled(2));
    CHECK(state.getRevision() == revision);
    state.setActive(true);
    CHECK(state.shouldApply());

    state.setAllEnabled(false);
    CHECK(state.isActive() && !state.shouldApply());
    CHECK(state.getRevision() != revision);
    state.setAllEnabled(true);
    CHECK(state.isEnabled(0) && state.isEnabled(1) && state.isEnabled(2) && state.isEnabled(3));

    CHECK(!EffectState({}, {}, true).shouldApply());
    CHECK(!EffectState({"cas"}, {}, false).isActive());
    return 0;
}
