#include "effect_state.hpp"

#include <algorithm>

namespace vkBasalt
{
    namespace
    {
        bool containsName(const std::vector<std::string>& names, const std::string& name)
        {
            return std::find(names.begin(), names.end(), name) != names.end();
        }

        std::string joinNames(const std::vector<std::string>& names)
        {
            std::string result;
            for (size_t i = 0; i < names.size(); i++)
            {
                result += (i > 0 ? ":" : "") + names[i];
            }
            // an empty name at the end would get lost
            if (!names.empty() && names.back().empty())
                result += ":";
            return result;
        }
    } // namespace

    EffectState::EffectState(const std::vector<std::string>& configuredNames,
                             const std::vector<std::string>& disabledNames,
                             bool                            active,
                             const std::vector<std::string>& extraNames) :
        names(configuredNames), configuredCount(configuredNames.size()), savedNames(configuredNames), savedDisabledNames(disabledNames),
        active(active), savedActive(active)
    {
        for (const std::string& name : names)
        {
            enabled.push_back(!containsName(disabledNames, name));
        }
        for (const std::string& name : extraNames)
        {
            if (!containsName(names, name))
                names.push_back(name);
        }
        enabled.resize(names.size(), false);
        errors.resize(names.size());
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

    size_t EffectState::getConfiguredCount() const
    {
        return configuredCount;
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
        if (enabled && index >= configuredCount)
            errors[index].clear();
        if (this->enabled[index] != enabled)
        {
            this->enabled[index] = enabled;
            revision++;
        }
    }

    const std::string& EffectState::getError(size_t index) const
    {
        return errors[index];
    }

    void EffectState::setError(size_t index, const std::string& error)
    {
        errors[index] = error;
        if (!error.empty() && index >= configuredCount)
            setEnabled(index, false);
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

        std::vector<std::string> usedNames = getUsedNames();
        if (usedNames != savedNames)
            options["effects"] = joinNames(usedNames);

        std::vector<std::string> disabledNames = getDisabledNames();
        if (disabledNames != savedDisabledNames)
            options["disabledEffects"] = joinNames(disabledNames);
        return options;
    }

    void EffectState::setSaved()
    {
        savedNames         = getUsedNames();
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

    // What the effects option has to contain
    std::vector<std::string> EffectState::getUsedNames() const
    {
        std::vector<std::string> usedNames;
        for (size_t i = 0; i < names.size(); i++)
        {
            if (i < configuredCount || enabled[i])
                usedNames.push_back(names[i]);
        }
        return usedNames;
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
        for (size_t i = 0; i < configuredCount; i++)
        {
            if (!names[i].empty() && !isAnyEnabled(names[i]) && !containsName(disabledNames, names[i]))
                disabledNames.push_back(names[i]);
        }
        return disabledNames;
    }
} // namespace vkBasalt
