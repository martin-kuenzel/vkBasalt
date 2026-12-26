#ifndef EFFECT_SETTINGS_HPP_INCLUDED
#define EFFECT_SETTINGS_HPP_INCLUDED

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "config.hpp"

#include "reshade/effect_module.hpp"

namespace vkBasalt
{
    // Used if there is no such option in the config file
    namespace defaults
    {
        inline constexpr float   casSharpness                = 0.4f;
        inline constexpr float   dlsSharpness                = 0.5f;
        inline constexpr float   dlsDenoise                  = 0.17f;
        inline constexpr float   fxaaQualitySubpix           = 0.75f;
        inline constexpr float   fxaaQualityEdgeThreshold    = 0.125f;
        inline constexpr float   fxaaQualityEdgeThresholdMin = 0.0312f;
        inline constexpr float   smaaThreshold               = 0.05f;
        inline constexpr int32_t smaaMaxSearchSteps          = 32;
        inline constexpr int32_t smaaMaxSearchStepsDiag      = 16;
        inline constexpr int32_t smaaCornerRounding          = 25;
        inline constexpr float   debandAvgdiff               = 3.4f;
        inline constexpr float   debandMaxdiff               = 6.8f;
        inline constexpr float   debandMiddiff               = 3.3f;
        inline constexpr float   debandRange                 = 16.0f;
        inline constexpr int32_t debandIterations            = 4;
    } // namespace defaults

    // Whether it is an option of vkBasalt itself. Uniforms and shaders with these names would change something else.
    bool isReservedOption(const std::string& name);

    // Describes an option of an effect that can be changed while the game is running
    struct EffectSetting
    {
        enum class Type
        {
            Bool,
            Int,
            Float,
            Choice, // an index into items
        };

        std::string              name; // of the option in the config
        std::string              label;
        std::string              tooltip;
        Type                     type         = Type::Float;
        double                   defaultValue = 0.0;
        double                   min          = 0.0; // there is no limit if min == max
        double                   max          = 0.0;
        double                   step         = 0.0; // 0 if it is unknown
        std::vector<std::string> items;
        std::vector<std::string> itemValues; // what the config contains for the items, their index if it is empty

        bool hasRange() const;
        // The number of decimals that is needed to show the value
        int getPrecision() const;

        double getValue(Config& config) const;
        void   setValue(Config& config, double value) const;
    };

    std::vector<double> getSettingValues(const std::vector<EffectSetting>& settings, Config& config);

    // The settings of the effects that are not ReShade shaders
    std::vector<EffectSetting> getBuiltinSettings(const std::string& effectName);

    // The settings of a ReShade shader. The pathOptions are the options that contain the paths of shaders and other files.
    std::vector<EffectSetting> getReshadeSettings(const std::vector<reshadefx::uniform_info>& specConstants,
                                                  const std::vector<std::string>&             pathOptions);

    // Decides when changed settings are applied, since that is too slow to do it for every step of a slider
    class SettingsThrottle
    {
    public:
        using Clock = std::chrono::steady_clock;

        // Has to be called regularly until it returns true
        bool isDue(uint64_t revision, Clock::time_point now);
        void setApplied(uint64_t revision);
        // How long it took to apply the settings
        void setCost(Clock::duration cost, Clock::time_point now);

    private:
        uint64_t          appliedRevision = 0;
        uint64_t          pendingRevision = 0;
        Clock::time_point pendingSince;
        Clock::time_point lastApplied;
        Clock::duration   cost{0};
    };
} // namespace vkBasalt

#endif // EFFECT_SETTINGS_HPP_INCLUDED
