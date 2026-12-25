#ifndef EFFECT_STATE_HPP_INCLUDED
#define EFFECT_STATE_HPP_INCLUDED

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace vkBasalt
{
    // Keeps track of which of the configured effects are turned on.
    // It is independent of the swapchains, so that the selection survives e.g. a change of the resolution.
    class EffectState
    {
    public:
        EffectState(const std::vector<std::string>& names, const std::vector<std::string>& disabledNames, bool active);

        // The main switch, it doesn't change the selection of the individual effects
        bool isActive() const;
        void setActive(bool active);

        size_t             count() const;
        const std::string& getName(size_t index) const;
        bool               isEnabled(size_t index) const;
        void               setEnabled(size_t index, bool enabled);

        // false if the image can be presented as it is
        bool shouldApply() const;

        // Changes every time the selection of the individual effects changes
        uint64_t getRevision() const;

        // The options that have to be changed in the config to get the current state when started again.
        // They only know names, so an effect that is used more than once is saved as turned on unless all of them are off.
        std::map<std::string, std::string> getChangedOptions() const;
        // Has to be called after the changed options were saved
        void setSaved();
        // The first name that has effects which are turned on and others which are off, empty if there is none
        std::string getMixedName() const;

    private:
        std::vector<std::string> names;
        std::vector<std::string> savedDisabledNames;
        std::vector<bool>        enabled;
        bool                     active;
        bool                     savedActive;
        uint64_t                 revision = 0;

        bool                     isAnyEnabled(const std::string& name) const;
        std::vector<std::string> getDisabledNames() const;
    };
} // namespace vkBasalt

#endif // EFFECT_STATE_HPP_INCLUDED
