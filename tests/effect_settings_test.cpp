#include "effect_settings.hpp"

#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>

#include "logger.hpp"

#define CHECK(condition) \
    if (!(condition)) \
    { \
        std::cerr << __FILE__ << ":" << __LINE__ << ": " << #condition << std::endl; \
        std::exit(1); \
    }

using namespace vkBasalt;

Logger Logger::s_instance;

static Config createConfig(const std::string& content)
{
    const char* fileName = "effect_settings_test.conf";
    std::ofstream(fileName) << content;
    setenv("VKBASALT_CONFIG_FILE", fileName, 1);
    Config config;
    std::remove(fileName);
    return config;
}

static reshadefx::annotation createAnnotation(const std::string& name, float value)
{
    reshadefx::annotation annotation;
    annotation.name              = name;
    annotation.type.base         = reshadefx::type::t_float;
    annotation.value.as_float[0] = value;
    return annotation;
}

static reshadefx::annotation createAnnotation(const std::string& name, const std::string& value)
{
    reshadefx::annotation annotation;
    annotation.name              = name;
    annotation.type.base         = reshadefx::type::t_string;
    annotation.value.string_data = value;
    return annotation;
}

static reshadefx::uniform_info
createUniform(const std::string& name, reshadefx::type::datatype type, std::vector<reshadefx::annotation> annotations = {})
{
    reshadefx::uniform_info uniform;
    uniform.name                         = name;
    uniform.type.base                    = type;
    uniform.type.rows                    = 1;
    uniform.type.cols                    = 1;
    uniform.annotations                  = annotations;
    uniform.initializer_value.as_uint[0] = 0;
    return uniform;
}

static void testConfig()
{
    Config   config   = createConfig("casSharpness = 0.4\ntoggleKey = Home\n");
    uint64_t revision = config.getRevision();
    CHECK(config.getChangedOptions().empty());

    config.setOption("casSharpness", "0.8");
    CHECK(config.getOption<float>("casSharpness") == 0.8f);
    CHECK(config.getRevision() != revision);
    CHECK(config.getChangedOptions().size() == 1 && config.getChangedOptions().at("casSharpness") == "0.8");
    CHECK(Config(config).getOption<float>("casSharpness") == 0.8f);

    // no change, no new revision
    revision = config.getRevision();
    config.setOption("casSharpness", "0.8");
    config.resetOption("toggleKey");
    CHECK(config.getRevision() == revision);

    // the value of the config file isn't a change
    config.setOption("casSharpness", "0.4");
    CHECK(config.getRevision() != revision);
    CHECK(config.getChangedOptions().empty());

    config.setOption("dlsDenoise", "1");
    config.resetOption("dlsDenoise");
    CHECK(config.getChangedOptions().empty());
    CHECK(config.getOption<float>("dlsDenoise", 0.17f) == 0.17f);

    CHECK(Config::convertToOption(0.4f) == "0.4");
    CHECK(Config::convertToOption(-1.0f) == "-1");
    for (float value : {0.1f, 1.0f / 3.0f, -0.0312f, 1e-20f, 16777217.0f, FLT_MAX, FLT_MIN})
    {
        config.setOption("value", Config::convertToOption(value));
        CHECK(config.getOption<float>("value") == value);
    }
}

static void testBuiltinSettings()
{
    Config config = createConfig("smaaEdgeDetection = color\nsmaaMaxSearchSteps = invalid\n");

    for (const char* name : {"cas", "dls", "fxaa", "smaa", "deband"})
    {
        std::vector<EffectSetting> settings = getBuiltinSettings(name);
        CHECK(!settings.empty());
        for (const EffectSetting& setting : settings)
        {
            if (setting.type == EffectSetting::Type::Choice)
                continue;
            CHECK(setting.hasRange() && setting.min <= setting.defaultValue && setting.defaultValue <= setting.max);
            CHECK(setting.getValue(config) == setting.defaultValue);
            setting.setValue(config, setting.max);
            CHECK(float(setting.getValue(config)) == float(setting.max));
        }
    }
    CHECK(getBuiltinSettings("lut").empty());
    CHECK(getBuiltinSettings("colorfulness").empty());
    CHECK(getBuiltinSettings("cas")[0].getPrecision() == 3);
    CHECK(getBuiltinSettings("fxaa")[2].getPrecision() == 4);

    EffectSetting edgeDetection = getBuiltinSettings("smaa")[0];
    CHECK(edgeDetection.getValue(config) == 1.0);
    edgeDetection.setValue(config, 0.0);
    CHECK(config.getOption<std::string>("smaaEdgeDetection") == "luma");
    CHECK(edgeDetection.getValue(config) == 0.0);
}

static void testReshadeSettings()
{
    auto strength = createUniform("Strength",
                                  reshadefx::type::t_float,
                                  {createAnnotation("ui_min", 0.0f),
                                   createAnnotation("ui_max", 2.0f),
                                   createAnnotation("ui_label", "The strength"),
                                   createAnnotation("ui_tooltip", "100% is a lot")});

    strength.initializer_value.as_float[0] = 0.25f;

    auto mode = createUniform(
        "Mode", reshadefx::type::t_int, {createAnnotation("ui_type", "combo"), createAnnotation("ui_items", std::string("Off\0On\0", 7))});
    mode.initializer_value.as_int[0] = 1;

    auto invert                         = createUniform("Invert", reshadefx::type::t_bool);
    invert.initializer_value.as_uint[0] = 1;

    auto array              = createUniform("Array", reshadefx::type::t_float);
    array.type.array_length = 1;

    std::vector<EffectSetting> settings = getReshadeSettings(
        {
            strength,
            createUniform("", reshadefx::type::t_float),
            createUniform("Color", reshadefx::type::t_float),
            createUniform("Color", reshadefx::type::t_float),
            array,
            mode,
            createUniform("Hidden", reshadefx::type::t_float, {createAnnotation("hidden", 1.0f)}),
            createUniform("shader", reshadefx::type::t_float),
            createUniform("effects", reshadefx::type::t_float),
            invert,
            createUniform("Count", reshadefx::type::t_uint),
            createUniform("Huge", reshadefx::type::t_float, {createAnnotation("ui_min", -FLT_MAX), createAnnotation("ui_max", FLT_MAX)}),
        },
        {"shader"});
    CHECK(settings.size() == 5);

    CHECK(settings[0].name == "Strength" && settings[0].label == "The strength" && settings[0].tooltip == "100% is a lot");
    CHECK(settings[0].type == EffectSetting::Type::Float && settings[0].min == 0.0 && settings[0].max == 2.0);
    CHECK(settings[1].type == EffectSetting::Type::Choice && settings[1].items == std::vector<std::string>({"Off", "On"}));
    CHECK(settings[2].type == EffectSetting::Type::Bool && settings[2].label == "Invert");
    CHECK(settings[3].type == EffectSetting::Type::Int && settings[3].hasRange() && settings[3].min == 0.0);
    CHECK(!settings[4].hasRange());

    Config config = createConfig("");
    CHECK(getSettingValues(settings, config) == std::vector<double>({0.25, 1.0, 1.0, 0.0, 0.0}));

    settings[0].setValue(config, 1.5);
    settings[1].setValue(config, 0.0);
    settings[2].setValue(config, 0.0);
    settings[3].setValue(config, 7.0);
    CHECK(config.getOption<float>("Strength") == 1.5f);
    CHECK(config.getOption<int32_t>("Mode", 5) == 0);
    CHECK(config.getOption<bool>("Invert", true) == false);
    CHECK(config.getOption<int32_t>("Count") == 7);
    CHECK(getSettingValues(settings, config) == std::vector<double>({1.5, 0.0, 0.0, 7.0, 0.0}));
}

static void testThrottle()
{
    using std::chrono::milliseconds;
    SettingsThrottle                    throttle;
    SettingsThrottle::Clock::time_point now;
    now += std::chrono::hours(1);

    throttle.setApplied(1);
    CHECK(!throttle.isDue(1, now));
    CHECK(throttle.isDue(2, now));
    throttle.setApplied(2);
    throttle.setCost(milliseconds(10), now);

    // a slider that is moved all the time still gets applied now and then
    CHECK(!throttle.isDue(3, now + milliseconds(20)));
    CHECK(throttle.isDue(4, now + milliseconds(40)));
    throttle.setApplied(4);
    now += milliseconds(40);

    // not if it is slow
    throttle.setCost(milliseconds(100), now);
    CHECK(!throttle.isDue(5, now + milliseconds(900)));
    CHECK(!throttle.isDue(6, now + milliseconds(1000)));
    CHECK(!throttle.isDue(6, now + milliseconds(1200)));
    CHECK(throttle.isDue(6, now + milliseconds(1250)));
}

int main()
{
    // there are invalid values on purpose
    setenv("VKBASALT_NOTIFY", "0", 1);

    testConfig();
    testBuiltinSettings();
    testReshadeSettings();
    testThrottle();
    return 0;
}
