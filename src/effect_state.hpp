#ifndef EFFECT_STATE_HPP_INCLUDED
#define EFFECT_STATE_HPP_INCLUDED

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace vkBasalt
{
    // Keeps track of which effects are turned on. The configured ones are in the effects option of the config and come first.
    // They are followed by the extra ones, which are all other available effects and always start turned off.
    // It is independent of the swapchains, so that the selection survives e.g. a change of the resolution.
    class EffectState
    {
    public:
        // Extra names that are configured as well are ignored
        EffectState(const std::vector<std::string>& configuredNames,
                    const std::vector<std::string>& disabledNames,
                    bool                            active,
                    const std::vector<std::string>& extraNames = {});

        // The main switch, it doesn't change the selection of the individual effects
        bool isActive() const;
        void setActive(bool active);

        size_t count() const;
        // The effects with a lower index are the configured ones. This doesn't change when extra effects are saved.
        size_t             getConfiguredCount() const;
        const std::string& getName(size_t index) const;
        bool               isEnabled(size_t index) const;
        // Turning on an extra effect clears its error
        void setEnabled(size_t index, bool enabled);

        // Why the effect can't be used, empty if there is no error
        const std::string& getError(size_t index) const;
        // An error turns an extra effect off, the selection of the configured ones stays
        void setError(size_t index, const std::string& error);

        // false if the image can be presented as it is
        bool shouldApply() const;

        // Changes every time the selection of the individual effects changes
        uint64_t getRevision() const;

        // The options that have to be changed in the config to get the current state when started again.
        // Extra effects that are turned on get configured.
        // The options only know names, so an effect that is used more than once is saved as turned on unless all of them are off.
        std::map<std::string, std::string> getChangedOptions() const;
        // Has to be called after the changed options were saved
        void setSaved();
        // The first name that has effects which are turned on and others which are off, empty if there is none
        std::string getMixedName() const;

    private:
        std::vector<std::string> names;
        size_t                   configuredCount;
        std::vector<std::string> savedNames;
        std::vector<std::string> savedDisabledNames;
        std::vector<bool>        enabled;
        std::vector<std::string> errors;
        bool                     active;
        bool                     savedActive;
        uint64_t                 revision = 0;

        bool                     isAnyEnabled(const std::string& name) const;
        std::vector<std::string> getUsedNames() const;
        std::vector<std::string> getDisabledNames() const;
    };
} // namespace vkBasalt

#endif // EFFECT_STATE_HPP_INCLUDED
