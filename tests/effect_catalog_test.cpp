#include "effect_catalog.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

#include <unistd.h>

#include "effect_state.hpp"
#include "logger.hpp"

#define CHECK(condition) \
    if (!(condition)) \
    { \
        std::cerr << __FILE__ << ":" << __LINE__ << ": " << #condition << std::endl; \
        std::exit(1); \
    }

using namespace vkBasalt;
namespace fs = std::filesystem;

using Names = std::vector<std::string>;

Logger Logger::s_instance;

static void writeTestFile(const fs::path& path, const std::string& content = "")
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << content;
}

static Config loadConfig(const fs::path& path, const std::map<std::string, std::string>& options)
{
    writeTestFile(path, setConfigOptions("", options));
    setenv("VKBASALT_CONFIG_FILE", path.c_str(), 1);
    return Config();
}

// Without the built-in effects
static Names getShaderNames(const EffectCatalog& catalog)
{
    const Names builtins = {"cas", "deband", "dls", "fxaa", "smaa"};
    CHECK(catalog.getNames().size() >= builtins.size() && std::equal(builtins.begin(), builtins.end(), catalog.getNames().begin()));
    return Names(catalog.getNames().begin() + builtins.size(), catalog.getNames().end());
}

static void testBuiltins(const fs::path& directory)
{
    const Names names      = {"cas", "deband", "dls", "fxaa", "smaa"};
    const Names namesOfLut = {"cas", "deband", "dls", "fxaa", "lut", "smaa"};

    fs::path configFile = directory / "builtins.conf";
    Config   config     = loadConfig(configFile, {});
    CHECK(EffectCatalog(config).getNames() == names);

    fs::path lut = directory / "lut.png";
    config.setOption("lutFile", lut);
    CHECK(EffectCatalog(config).getNames() == names);
    writeTestFile(lut);
    CHECK(EffectCatalog(config).getNames() == namesOfLut);
    config.setOption("lutFile", directory);
    CHECK(EffectCatalog(config).getNames() == names);

    // missing and unusable directories
    for (const fs::path& path : {fs::path("/path/to/reshade-shaders/Shaders"), lut, directory / std::string(300, 'a')})
    {
        config.setOption("reshadeIncludePath", path);
        CHECK(EffectCatalog(config).getNames() == names);
    }
}

static void testDiscovery(const fs::path& directory)
{
    fs::path shaders = directory / "Shaders";
    fs::path other   = directory / "other";
    writeTestFile(shaders / "b.fx");
    writeTestFile(shaders / "C.FX");
    writeTestFile(shaders / "a b#=.x.fx");
    writeTestFile(shaders / "ReShade.fxh");
    writeTestFile(shaders / "1" / "deep.fx");
    writeTestFile(shaders / "1" / "2" / "same.fx");
    writeTestFile(shaders / "z" / "same.fx");
    writeTestFile(shaders / "y" / "same.fx");
    writeTestFile(shaders / "1" / "2" / "3" / "4" / "last.fx");
    writeTestFile(shaders / "1" / "2" / "3" / "4" / "5" / "tooDeep.fx");
    writeTestFile(shaders / ".git" / "hidden.fx");
    fs::create_directories(shaders / "directory.fx");

    // can't be used as a name
    for (const char* name : {"a:b", "a\"b", "a\nb", "a\tb", " a", "a ", "", "cas", "lut", "effects", "reshadeIncludePath"})
    {
        writeTestFile(shaders / (std::string(name) + ".fx"));
    }

    // only links to files are followed
    writeTestFile(other / "linked.fx");
    writeTestFile(other / "unlinked.fx");
    fs::create_symlink("../other/linked.fx", shaders / "link.fx");
    fs::create_symlink("../other/linked.fx", shaders / "second link.fx");
    fs::create_symlink("../other", shaders / "links");
    fs::create_symlink(".", shaders / "loop");
    fs::create_symlink("missing", shaders / "broken.fx");
    fs::create_symlink("circle.fx", shaders / "circle.fx");

    Config        config = loadConfig(directory / "discovery.conf", {{"reshadeIncludePath", shaders}});
    EffectCatalog catalog(config);
    CHECK(getShaderNames(catalog) == Names({"a b#=.x", "b", "C", "deep", "last", "link", "same"}));
    CHECK(catalog.getShaderFile("C") == shaders / "C.FX");
    CHECK(catalog.getShaderFile("same") == shaders / "y" / "same.fx");
    CHECK(catalog.getShaderFile("link") == shaders / "link.fx");
    CHECK(catalog.getShaderFile("second link") == shaders / "second link.fx");
    CHECK(catalog.getShaderFile("cas").empty() && catalog.getShaderFile("lut").empty() && catalog.getShaderFile("unknown").empty());
    CHECK(catalog.getPathOptions().empty());

    // the directory itself can be a link
    fs::create_symlink("Shaders", directory / "link to shaders");
    config.setOption("reshadeIncludePath", directory / "link to shaders" / "");
    CHECK(EffectCatalog(config).getNames() == catalog.getNames());
}

static void testPrecedence(const fs::path& directory)
{
    fs::path shaders = directory / "precedence";
    fs::path own     = directory / "own";
    for (const char* name : {"A", "B", "D", "Missing", "Vibrance"})
    {
        writeTestFile(shaders / (std::string(name) + ".fx"));
    }
    writeTestFile(own / "a.Fx");
    writeTestFile(own / "text.txt");
    fs::create_symlink(shaders / "B.fx", own / "link.fx");

    Config        config = loadConfig(directory / "precedence.conf",
                                      {{"reshadeIncludePath", shaders},
                                       {"A", own / "a.Fx"},
                                       {"renamed", own / "link.fx"}, // the same file as B
                                       {"text", own / "text.txt"},
                                       {"Missing", own / "missing.fx"},
                                       {"gone", own / "gone.fx"},
                                       {"relative", "gone.fx"},
                                       {"directory", own},
                                       {"Vibrance", "0.15"},
                                       {"number", "1"},
                                       {"x:y", own / "a.Fx"},
                                       {"smaa", own / "a.Fx"}});
    EffectCatalog catalog(config);
    CHECK(getShaderNames(catalog) == Names({"A", "D", "Missing", "renamed", "Vibrance"}));
    CHECK(catalog.getShaderFile("A") == own / "a.Fx");
    CHECK(catalog.getShaderFile("renamed") == own / "link.fx");
    CHECK(catalog.getShaderFile("B") == shaders / "B.fx");
    CHECK(catalog.getShaderFile("text") == own / "text.txt");
    CHECK(catalog.getShaderFile("Missing") == shaders / "Missing.fx");
    CHECK(catalog.getShaderFile("Vibrance") == shaders / "Vibrance.fx");
    CHECK(catalog.getShaderFile("gone") == own / "gone.fx");
    CHECK(catalog.getShaderFile("relative") == "gone.fx");
    CHECK(catalog.getShaderFile("number").empty() && catalog.getShaderFile("smaa").empty());

    // a uniform can only have the name of a shader if the option isn't its path
    CHECK(catalog.getPathOptions() == Names({"A", "Missing", "directory", "gone", "relative", "renamed", "smaa", "text", "x:y"}));
}

static void testLimits(const fs::path& directory)
{
    fs::path shaders = directory / "limits";
    writeTestFile(shaders / "first.fx");
    for (int i = 0; i < 10100; i++)
    {
        writeTestFile(shaders / "many" / (std::to_string(i) + ".fx"));
    }
    writeTestFile(shaders / "many" / "deeper" / "notReached.fx");

    Config        config = loadConfig(directory / "limits.conf", {{"reshadeIncludePath", shaders}});
    EffectCatalog catalog(config);
    size_t        count = getShaderNames(catalog).size();
    CHECK(count > 9900 && count <= 10000);
    CHECK(!catalog.getShaderFile("first").empty() && catalog.getShaderFile("notReached").empty());

    config.setOption("reshadeIncludePath", "/");
    CHECK(!EffectCatalog(config).getNames().empty());
}

// Saves extra effects and starts again
static void testRoundTrip(const fs::path& directory)
{
    fs::path shaders = directory / "round trip";
    writeTestFile(shaders / "a b#=c.fx");
    writeTestFile(shaders / "Tint.fx");

    auto createState = [](Config& config) {
        return EffectState(
            config.getOption<Names>("effects", {"cas"}), config.getOption<Names>("disabledEffects"), true, EffectCatalog(config).getNames());
    };

    fs::path    configFile = directory / "round trip.conf";
    Config      config     = loadConfig(configFile, {{"reshadeIncludePath", shaders}, {"disabledEffects", "Tint"}});
    EffectState state      = createState(config);
    CHECK(state.getConfiguredCount() == 1 && state.count() == 7 && state.getName(5) == "a b#=c" && state.getName(6) == "Tint");
    state.setEnabled(5, true);
    state.setEnabled(6, true);
    CHECK(config.save(state.getChangedOptions()).error.empty());
    state.setSaved();

    Config      newConfig;
    EffectState newState = createState(newConfig);
    CHECK(newConfig.getOption<Names>("effects") == Names({"cas", "a b#=c", "Tint"}));
    CHECK(newState.getConfiguredCount() == 3 && newState.count() == 7);
    CHECK(newState.isEnabled(0) && newState.isEnabled(1) && newState.isEnabled(2) && !newState.isEnabled(3));

    // the first state still knows what was there before
    state.setEnabled(5, false);
    state.setEnabled(6, false);
    CHECK(config.save(state.getChangedOptions()).error.empty());
    CHECK(Config().getOption<Names>("effects") == Names({"cas"}));
}

int main()
{
    std::string directoryName = (fs::temp_directory_path() / "vkBasalt_test_XXXXXX").string();
    CHECK(mkdtemp(directoryName.data()));
    fs::path directory = directoryName;

    testBuiltins(directory);
    testDiscovery(directory);
    testPrecedence(directory);
    testLimits(directory);
    testRoundTrip(directory);

    fs::remove_all(directory);
    return 0;
}
