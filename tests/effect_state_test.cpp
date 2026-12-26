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

static void testExtras()
{
    EffectState state({"smaa", "cas", "smaa"}, {"B", "cas"}, true, {"A", "cas", "B", "A", "C"});
    CHECK(state.count() == 6 && state.getConfiguredCount() == 3);
    CHECK(state.getName(2) == "smaa" && state.getName(3) == "A" && state.getName(4) == "B" && state.getName(5) == "C");
    CHECK(state.isEnabled(0) && !state.isEnabled(1) && !state.isEnabled(3) && !state.isEnabled(4) && !state.isEnabled(5));
    CHECK(state.getChangedOptions().empty());

    // they are added in the order of the indices
    state.setEnabled(5, true);
    CHECK(state.getChangedOptions() == Options({{"effects", "smaa:cas:smaa:C"}}));
    state.setEnabled(4, true);
    CHECK(state.getChangedOptions() == Options({{"effects", "smaa:cas:smaa:B:C"}, {"disabledEffects", "cas"}}));
    CHECK(state.getMixedName().empty());
    state.setEnabled(4, false);
    CHECK(state.getChangedOptions() == Options({{"effects", "smaa:cas:smaa:C"}}));
    state.setEnabled(4, true);
    state.setSaved();
    CHECK(state.getChangedOptions().empty() && state.getConfiguredCount() == 3 && state.count() == 6);

    // back to the original list
    state.setEnabled(5, false);
    CHECK(state.getChangedOptions() == Options({{"effects", "smaa:cas:smaa:B"}}));
    state.setEnabled(4, false);
    CHECK(state.getChangedOptions() == Options({{"effects", "smaa:cas:smaa"}}));
    state.setSaved();
    CHECK(state.getChangedOptions().empty());

    // a single extra effect is enough
    state.setEnabled(0, false);
    state.setEnabled(2, false);
    CHECK(!state.shouldApply());
    state.setEnabled(3, true);
    CHECK(state.shouldApply());

    // empty names don't move
    EffectState empty({"", "cas"}, {}, true, {"A"});
    empty.setEnabled(2, true);
    CHECK(empty.getChangedOptions() == Options({{"effects", ":cas:A"}}));
    EffectState last({""}, {}, true, {"A"});
    last.setEnabled(1, true);
    last.setSaved();
    last.setEnabled(1, false);
    CHECK(last.getChangedOptions() == Options({{"effects", ":"}}));
}

static void testErrors()
{
    EffectState state({"cas"}, {}, true, {"A"});
    CHECK(state.getError(0).empty() && state.getError(1).empty());

    // the selection of a configured effect stays
    uint64_t revision = state.getRevision();
    state.setError(0, "broken");
    CHECK(state.getError(0) == "broken" && state.isEnabled(0) && state.getRevision() == revision);
    state.setEnabled(0, false);
    state.setEnabled(0, true);
    CHECK(state.getError(0) == "broken");
    state.setError(0, "");
    CHECK(state.getError(0).empty() && state.isEnabled(0));

    // an extra one is turned off and not saved
    state.setEnabled(1, true);
    revision = state.getRevision();
    state.setError(1, "failed");
    CHECK(state.getError(1) == "failed" && !state.isEnabled(1) && state.getRevision() != revision);
    CHECK(state.getChangedOptions().empty());
    state.setEnabled(1, false);
    CHECK(state.getError(1) == "failed");
    state.setEnabled(1, true);
    CHECK(state.getError(1).empty() && state.isEnabled(1));
    state.setError(1, "");
    CHECK(state.isEnabled(1));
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
    testExtras();
    testErrors();
    return 0;
}
