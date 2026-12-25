#include "effect_settings.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace vkBasalt
{
    namespace
    {
        using Type = EffectSetting::Type;

        EffectSetting makeSetting(
            Type type, const std::string& name, const std::string& label, double defaultValue, double min, double max, const std::string& tooltip)
        {
            EffectSetting setting;
            setting.name         = name;
            setting.label        = label;
            setting.tooltip      = tooltip;
            setting.type         = type;
            setting.defaultValue = defaultValue;
            setting.min          = min;
            setting.max          = max;
            return setting;
        }

        const reshadefx::annotation* findAnnotation(const reshadefx::uniform_info& uniform, const std::string& name)
        {
            auto found = std::find_if(uniform.annotations.begin(), uniform.annotations.end(), [&name](const auto& a) { return a.name == name; });
            return found != uniform.annotations.end() ? &*found : nullptr;
        }

        std::string getStringAnnotation(const reshadefx::uniform_info& uniform, const std::string& name)
        {
            const reshadefx::annotation* pAnnotation = findAnnotation(uniform, name);
            return pAnnotation ? pAnnotation->value.string_data : "";
        }

        double convertConstant(const reshadefx::type& type, const reshadefx::constant& value)
        {
            switch (type.base)
            {
                case reshadefx::type::t_bool: return value.as_uint[0] != 0;
                case reshadefx::type::t_int: return value.as_int[0];
                case reshadefx::type::t_uint: return value.as_uint[0];
                case reshadefx::type::t_float: return value.as_float[0];
                default: return 0.0;
            }
        }

        double getNumberAnnotation(const reshadefx::uniform_info& uniform, const std::string& name)
        {
            const reshadefx::annotation* pAnnotation = findAnnotation(uniform, name);
            return pAnnotation ? convertConstant(pAnnotation->type, pAnnotation->value) : 0.0;
        }

        // The items are separated by '\0'
        std::vector<std::string> splitItems(const std::string& items)
        {
            std::vector<std::string> result;
            for (size_t begin = 0; begin < items.size();)
            {
                size_t end = std::min(items.find('\0', begin), items.size());
                result.push_back(items.substr(begin, end - begin));
                begin = end + 1;
            }
            return result;
        }

        // Uniforms with these names would change something else
        bool isReservedOption(const std::string& name)
        {
            static const char* const reserved[] = {"effects",
                                                   "disabledEffects",
                                                   "enableOnLaunch",
                                                   "toggleKey",
                                                   "overlayKey",
                                                   "overlayBlockInput",
                                                   "depthCapture",
                                                   "lutFile",
                                                   "reshadeTexturePath",
                                                   "reshadeIncludePath"};
            return std::find(std::begin(reserved), std::end(reserved), name) != std::end(reserved);
        }
    } // namespace

    bool EffectSetting::hasRange() const
    {
        return min < max;
    }

    int EffectSetting::getPrecision() const
    {
        if (type != Type::Float)
            return 0;
        double scale     = hasRange() ? max - min : 1.0;
        int    precision = 3 - int(std::floor(std::log10(scale)));
        if (step > 0.0)
            precision = std::max(precision, -int(std::floor(std::log10(step))));
        return std::clamp(precision, 1, 6);
    }

    double EffectSetting::getValue(Config& config) const
    {
        switch (type)
        {
            case Type::Bool: return config.getOption<bool>(name, defaultValue != 0.0);
            case Type::Float: return config.getOption<float>(name, float(defaultValue));
            case Type::Choice:
                if (!itemValues.empty())
                {
                    auto found = std::find(itemValues.begin(), itemValues.end(), config.getOption<std::string>(name));
                    return found != itemValues.end() ? double(found - itemValues.begin()) : defaultValue;
                }
                [[fallthrough]];
            default: return config.getOption<int32_t>(name, int32_t(defaultValue));
        }
    }

    void EffectSetting::setValue(Config& config, double value) const
    {
        switch (type)
        {
            case Type::Bool: config.setOption(name, value != 0.0 ? "True" : "False"); break;
            case Type::Float: config.setOption(name, Config::convertToOption(float(value))); break;
            case Type::Choice:
                if (!itemValues.empty())
                {
                    config.setOption(name, itemValues[size_t(value)]);
                    break;
                }
                [[fallthrough]];
            default: config.setOption(name, std::to_string(int32_t(value))); break;
        }
    }

    std::vector<double> getSettingValues(const std::vector<EffectSetting>& settings, Config& config)
    {
        std::vector<double> values;
        for (const EffectSetting& setting : settings)
        {
            values.push_back(setting.getValue(config));
        }
        return values;
    }

    std::vector<EffectSetting> getBuiltinSettings(const std::string& effectName)
    {
        using namespace defaults;

        if (effectName == "cas")
        {
            return {makeSetting(
                Type::Float, "casSharpness", "Sharpness", casSharpness, -1.0, 1.0, "Higher values are sharper, but cause more artefacts.")};
        }
        if (effectName == "dls")
        {
            return {
                makeSetting(Type::Float, "dlsSharpness", "Sharpness", dlsSharpness, 0.0, 1.0, "Higher values are sharper, but cause more artefacts."),
                makeSetting(Type::Float, "dlsDenoise", "Denoise", dlsDenoise, 0.0, 1.0, "Limits how much film grain gets sharpened."),
            };
        }
        if (effectName == "fxaa")
        {
            return {
                makeSetting(Type::Float,
                            "fxaaQualitySubpix",
                            "Subpixel quality",
                            fxaaQualitySubpix,
                            0.0,
                            1.0,
                            "Amount of sub-pixel aliasing removal. Higher values are softer, 0 turns it off."),
                makeSetting(Type::Float,
                            "fxaaQualityEdgeThreshold",
                            "Edge threshold",
                            fxaaQualityEdgeThreshold,
                            0.0,
                            0.5,
                            "The minimum local contrast that is needed to detect an edge. Lower values find more edges, but are slower."),
                makeSetting(Type::Float,
                            "fxaaQualityEdgeThresholdMin",
                            "Dark edge threshold",
                            fxaaQualityEdgeThresholdMin,
                            0.0,
                            0.1,
                            "Edges in areas that are darker than this are skipped."),
            };
        }
        if (effectName == "smaa")
        {
            EffectSetting edgeDetection = makeSetting(
                Type::Choice, "smaaEdgeDetection", "Edge detection", 0.0, 0.0, 0.0, "Color might catch more edges, but is more expensive.");
            edgeDetection.items      = {"Luma", "Color"};
            edgeDetection.itemValues = {"luma", "color"};
            return {
                edgeDetection,
                makeSetting(Type::Float, "smaaThreshold", "Threshold", smaaThreshold, 0.0, 0.5, "Lower values find more edges, but are slower."),
                makeSetting(Type::Int,
                            "smaaMaxSearchSteps",
                            "Search steps",
                            smaaMaxSearchSteps,
                            0.0,
                            112.0,
                            "Maximum steps of the horizontal and vertical pattern searches. Higher values are slower."),
                makeSetting(Type::Int,
                            "smaaMaxSearchStepsDiag",
                            "Diagonal search steps",
                            smaaMaxSearchStepsDiag,
                            0.0,
                            20.0,
                            "Maximum steps of the diagonal pattern searches. Higher values are slower."),
                makeSetting(
                    Type::Int, "smaaCornerRounding", "Corner rounding", smaaCornerRounding, 0.0, 100.0, "How much sharp corners will be rounded."),
            };
        }
        if (effectName == "deband")
        {
            // with a difference of 0 the shader would divide by 0
            return {
                makeSetting(Type::Float,
                            "debandAvgdiff",
                            "Average difference",
                            debandAvgdiff,
                            0.1,
                            20.0,
                            "Threshold for the difference to the average of the surrounding pixels. Higher values remove more banding and details."),
                makeSetting(Type::Float,
                            "debandMaxdiff",
                            "Maximum difference",
                            debandMaxdiff,
                            0.1,
                            20.0,
                            "Threshold for the biggest difference to a surrounding pixel. Higher values remove more banding and details."),
                makeSetting(Type::Float,
                            "debandMiddiff",
                            "Middle difference",
                            debandMiddiff,
                            0.1,
                            20.0,
                            "Threshold for the difference to the average of opposite pixels. Higher values remove more banding and details."),
                makeSetting(Type::Float, "debandRange", "Range", debandRange, 0.0, 64.0, "How far away the compared pixels can be."),
                makeSetting(Type::Int, "debandIterations", "Iterations", debandIterations, 1.0, 16.0, "Higher values are slower."),
            };
        }
        return {};
    }

    std::vector<EffectSetting> getReshadeSettings(const std::vector<reshadefx::uniform_info>& specConstants,
                                                  const std::vector<std::string>&             effectNames)
    {
        std::vector<EffectSetting> settings;
        for (const reshadefx::uniform_info& uniform : specConstants)
        {
            if (uniform.name.empty() || isReservedOption(uniform.name)
                || std::find(effectNames.begin(), effectNames.end(), uniform.name) != effectNames.end())
                continue;

            // The components of vectors share one name, so the config can't give them different values
            if (uniform.type.is_array() || std::count_if(specConstants.begin(), specConstants.end(), [&uniform](const auto& other) {
                                               return other.name == uniform.name;
                                           }) != 1)
                continue;

            if (getNumberAnnotation(uniform, "hidden") != 0.0 || findAnnotation(uniform, "source"))
                continue;

            EffectSetting setting;
            setting.name         = uniform.name;
            setting.label        = getStringAnnotation(uniform, "ui_label");
            setting.tooltip      = getStringAnnotation(uniform, "ui_tooltip");
            setting.defaultValue = convertConstant(uniform.type, uniform.initializer_value);
            if (setting.label.empty())
                setting.label = setting.name;

            switch (uniform.type.base)
            {
                case reshadefx::type::t_bool: setting.type = Type::Bool; break;
                case reshadefx::type::t_int:
                case reshadefx::type::t_uint: setting.type = Type::Int; break;
                case reshadefx::type::t_float: setting.type = Type::Float; break;
                default: continue;
            }

            std::string uiType = getStringAnnotation(uniform, "ui_type");
            if (setting.type == Type::Int && (uiType == "combo" || uiType == "list" || uiType == "radio"))
            {
                setting.items = splitItems(getStringAnnotation(uniform, "ui_items"));
                if (!setting.items.empty())
                    setting.type = Type::Choice;
            }

            if (setting.type == Type::Int || setting.type == Type::Float)
            {
                // bigger numbers are not supported by the sliders and are only used if there is no real limit
                constexpr double limit = 1e9;

                double min = getNumberAnnotation(uniform, "ui_min");
                double max = getNumberAnnotation(uniform, "ui_max");
                if (min < max && min >= -limit && max <= limit)
                {
                    setting.min = min;
                    setting.max = max;
                }
                else if (uniform.type.base == reshadefx::type::t_uint)
                {
                    setting.max = limit;
                }
                setting.step = std::max(0.0, getNumberAnnotation(uniform, "ui_step"));
            }

            settings.push_back(setting);
        }
        return settings;
    }

    bool SettingsThrottle::isDue(uint64_t revision, Clock::time_point now)
    {
        constexpr auto slow       = std::chrono::milliseconds(50);
        constexpr auto settleTime = std::chrono::milliseconds(250);

        if (revision == appliedRevision)
            return false;

        if (revision != pendingRevision)
        {
            pendingRevision = revision;
            pendingSince    = now;
        }

        // Anything slow would stutter while a slider is moved, so wait until it stopped
        if (cost > slow)
            return now - pendingSince >= settleTime;
        return now - lastApplied >= 4 * cost;
    }

    void SettingsThrottle::setApplied(uint64_t revision)
    {
        appliedRevision = revision;
    }

    void SettingsThrottle::setCost(Clock::duration cost, Clock::time_point now)
    {
        this->cost  = cost;
        lastApplied = now;
    }
} // namespace vkBasalt
