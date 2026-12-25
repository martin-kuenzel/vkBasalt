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

using Options = std::map<std::string, std::string>;

static void testSave()
{
    EffectState state({"smaa", "cas", "cas", "lut"}, {"unknown", "smaa", "lut"}, true);
    CHECK(state.getChangedOptions().empty() && state.getMixedName().empty());

    state.setActive(false);
    CHECK(state.getChangedOptions() == Options({{"enableOnLaunch", "False"}}));
    state.setActive(true);
    CHECK(state.getChangedOptions().empty());

    // the order doesn't change if the selection is the same again
    state.setEnabled(0, true);
    CHECK(state.getChangedOptions() == Options({{"disabledEffects", "unknown:lut"}}));
    state.setEnabled(0, false);
    CHECK(state.getChangedOptions().empty());

    // a name is only off if all of its effects are
    state.setEnabled(2, false);
    CHECK(state.getChangedOptions().empty() && state.getMixedName() == "cas");
    state.setEnabled(1, false);
    CHECK(state.getChangedOptions() == Options({{"disabledEffects", "unknown:smaa:lut:cas"}}));
    CHECK(state.getMixedName().empty());

    uint64_t revision = state.getRevision();
    state.setSaved();
    CHECK(state.getChangedOptions().empty() && state.getRevision() == revision);
    state.setEnabled(1, true);
    CHECK(state.getChangedOptions() == Options({{"disabledEffects", "unknown:smaa:lut"}}));

    EffectState single({"cas"}, {"cas"}, true);
    single.setEnabled(0, true);
    CHECK(single.getChangedOptions() == Options({{"disabledEffects", ""}}));
}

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

    // nothing to apply if every single effect is off
    for (size_t i = 0; i < state.count(); i++)
    {
        state.setEnabled(i, false);
    }
    CHECK(state.isActive() && !state.shouldApply());

    CHECK(!EffectState({}, {}, true).shouldApply());
    CHECK(!EffectState({"cas"}, {}, false).isActive());

    testSave();
    return 0;
}
