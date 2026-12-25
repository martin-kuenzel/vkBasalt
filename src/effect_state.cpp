#include "effect_state.hpp"

#include <algorithm>

namespace vkBasalt
{
    EffectState::EffectState(const std::vector<std::string>& names, const std::vector<std::string>& disabledNames, bool active) :
        names(names), active(active)
    {
        for (const std::string& name : names)
        {
            enabled.push_back(std::find(disabledNames.begin(), disabledNames.end(), name) == disabledNames.end());
        }
    }

    bool EffectState::isActive() const
    {
        return active;
    }

    void EffectState::setActive(bool active)
    {
        this->active = active;
    }

    size_t EffectState::count() const
    {
        return names.size();
    }

    const std::string& EffectState::getName(size_t index) const
    {
        return names[index];
    }

    bool EffectState::isEnabled(size_t index) const
    {
        return enabled[index];
    }

    void EffectState::setEnabled(size_t index, bool enabled)
    {
        if (this->enabled[index] != enabled)
        {
            this->enabled[index] = enabled;
            revision++;
        }
    }

    void EffectState::setAllEnabled(bool enabled)
    {
        for (size_t i = 0; i < count(); i++)
        {
            setEnabled(i, enabled);
        }
    }

    bool EffectState::shouldApply() const
    {
        return active && std::find(enabled.begin(), enabled.end(), true) != enabled.end();
    }

    uint64_t EffectState::getRevision() const
    {
        return revision;
    }
} // namespace vkBasalt
