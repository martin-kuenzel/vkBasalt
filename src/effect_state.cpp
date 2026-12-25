#include "effect_state.hpp"

#include <algorithm>

namespace vkBasalt
{
    EffectState::EffectState(const std::vector<std::string>& names, const std::vector<std::string>& disabledNames, bool active) :
        names(names), savedDisabledNames(disabledNames), active(active), savedActive(active)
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

    bool EffectState::shouldApply() const
    {
        return active && std::find(enabled.begin(), enabled.end(), true) != enabled.end();
    }

    uint64_t EffectState::getRevision() const
    {
        return revision;
    }

    std::map<std::string, std::string> EffectState::getChangedOptions() const
    {
        std::map<std::string, std::string> options;
        if (active != savedActive)
            options["enableOnLaunch"] = active ? "True" : "False";

        std::vector<std::string> disabledNames = getDisabledNames();
        if (disabledNames != savedDisabledNames)
        {
            std::string& option = options["disabledEffects"];
            for (const std::string& name : disabledNames)
            {
                option += (option.empty() ? "" : ":") + name;
            }
        }
        return options;
    }

    void EffectState::setSaved()
    {
        savedDisabledNames = getDisabledNames();
        savedActive        = active;
    }

    std::string EffectState::getMixedName() const
    {
        for (size_t i = 0; i < names.size(); i++)
        {
            if (!enabled[i] && isAnyEnabled(names[i]))
                return names[i];
        }
        return "";
    }

    bool EffectState::isAnyEnabled(const std::string& name) const
    {
        for (size_t i = 0; i < names.size(); i++)
        {
            if (enabled[i] && names[i] == name)
                return true;
        }
        return false;
    }

    // Keeps the order of the saved names and the ones of effects that are not used
    std::vector<std::string> EffectState::getDisabledNames() const
    {
        std::vector<std::string> disabledNames;
        for (const std::string& name : savedDisabledNames)
        {
            if (!isAnyEnabled(name))
                disabledNames.push_back(name);
        }
        for (const std::string& name : names)
        {
            if (!name.empty() && !isAnyEnabled(name) && std::find(disabledNames.begin(), disabledNames.end(), name) == disabledNames.end())
                disabledNames.push_back(name);
        }
        return disabledNames;
    }
} // namespace vkBasalt
