#include "config_file.hpp"
#include "config.hpp"
#include "game_locale.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>

#include <sys/stat.h>
#include <unistd.h>

#include "logger.hpp"

#define CHECK(condition) \
    if (!(condition)) \
    { \
        std::cerr << __FILE__ << ":" << __LINE__ << ": " << #condition << std::endl; \
        std::exit(1); \
    }

using namespace vkBasalt;
namespace fs = std::filesystem;

using Options = std::map<std::string, std::string>;

Logger Logger::s_instance;

static void writeTestFile(const fs::path& path, const std::string& content)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << content;
}

static std::string readTestFile(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), {});
}

static size_t countFiles(const fs::path& directory)
{
    return std::distance(fs::directory_iterator(directory), {});
}

static std::string getError(const ConfigLocation& location, const Options& options)
{
    try
    {
        saveConfigFile(location, options);
    }
    catch (const std::runtime_error& e)
    {
        return e.what();
    }
    return "";
}

static void testContent()
{
    // nothing else changes
    CHECK(setConfigOptions("#a = 1\n\n  a\t=  1  # note = 2\nb = 3", {{"a", "0.5"}}) == "#a = 1\n\n  a\t=  0.5  # note = 2\nb = 3");
    CHECK(setConfigOptions("a=1#x\n", {{"a", "2"}}) == "a=2#x\n");
    CHECK(setConfigOptions("a = \"1 #\" # x\n", {{"a", "2"}}) == "a = 2 # x\n");
    CHECK(setConfigOptions("a = \"1 # x\n", {{"a", "2"}}) == "a = 2\n");
    CHECK(setConfigOptions("a = 1 = 2\n", {{"a", "2"}}) == "a = 2\n");
    CHECK(setConfigOptions("\"a\" = 1\n", {{"a", "2"}}) == "\"a\" = 2\n");
    CHECK(setConfigOptions("a = \"1\" #x\n", {{"a", "1"}}) == "a = \"1\" #x\n");
    CHECK(setConfigOptions("ab = 1\nA = 1\na\n", {{"a", "2"}}) == "ab = 1\nA = 1\na\na = 2\n");

    // the last one is effective
    CHECK(setConfigOptions("a = 1\na = 2\nb = 1\n", {{"a", "3"}}) == "a = 1\na = 3\nb = 1\n");
    CHECK(setConfigOptions("a = 1\na = 2\n", {{"a", "1"}}) == "a = 1\na = 1\n");
    CHECK(setConfigOptions("a = 1\na =\n", {{"a", "3"}}) == "a = 3\na =\n");

    // new options
    CHECK(setConfigOptions("", {{"a", "1"}, {"b", "2"}}) == "a = 1\nb = 2\n");
    CHECK(setConfigOptions("x = 1", {{"a", "1"}}) == "x = 1\na = 1\n");
    CHECK(setConfigOptions("x = 1\r\ny = 1", {{"a", "1"}}) == "x = 1\r\ny = 1\r\na = 1\r\n");

    // CRLF
    CHECK(setConfigOptions("a = 1\r\nb = 2 # x\r\nc = 3\r\n", {{"a", "5"}, {"b", "6"}}) == "a = 5\r\nb = 6 # x\r\nc = 3\r\n");
    CHECK(setConfigOptions("a = 1\r\n", {{"a", "1"}}) == "a = 1\r\n");

    // empty lists, they don't pile up lines
    std::string cleared = setConfigOptions("a = 1 # x\na = 2\n#a = 3\n", {{"a", ""}});
    CHECK(cleared == "a =  # x\na = \n#a = 3\n");
    CHECK(setConfigOptions(cleared, {{"a", ""}}) == cleared);
    CHECK(setConfigOptions(cleared, {{"a", "4"}}) == "a =  # x\na = 4\n#a = 3\n");
    CHECK(setConfigOptions("a =  # x\n", {{"a", "4"}}) == "a = 4 # x\n");
    CHECK(setConfigOptions("a=#x\n", {{"a", "4"}}) == "a=4 #x\n");
    CHECK(setConfigOptions("a=", {{"a", "4"}}) == "a=4");
    CHECK(setConfigOptions("b = 1\n", {{"a", ""}}) == "b = 1\n");

    for (const char* value : {"a\"b", "a\nb"})
    {
        bool failed = false;
        try
        {
            setConfigOptions("a = 1\n", {{"a", value}});
        }
        catch (const std::runtime_error&)
        {
            failed = true;
        }
        CHECK(failed);
    }
}

static void testRoundTrip(const fs::path& directory)
{
    const Options options = {
        {"plain", "0.5"}, {"space", " a b\t"}, {"hash", "/a#b"}, {"equals", "a=b=c"}, {"return", "a\r"}, {"list", "smaa:lut"}, {"odd key#=", "1"}};
    const std::string contents[] = {
        "",
        "keep = \"x y\" # comment",
        "plain = 1\r\nspace=\"\"\r\nhash = \"a # b\r\nkeep = \"x y\"\r\n",
        "list = a # b\nequals = = =\nreturn\nplain = 3\nplain =\nkeep = \"x y\"\n",
    };
    fs::path path = directory / "round trip.conf";
    setenv("VKBASALT_CONFIG_FILE", path.c_str(), 1);
    for (const std::string& content : contents)
    {
        writeTestFile(path, setConfigOptions(content, options));
        Config config;
        for (const auto& [key, value] : options)
        {
            CHECK(config.getOption<std::string>(key) == value);
        }
        CHECK(content.empty() || config.getOption<std::string>("keep") == "x y");
    }
    writeTestFile(path, "on = True\r\nname = a\r\nlast = b\r");
    Config config;
    CHECK(config.getOption<bool>("on") && config.getOption<std::string>("name") == "a" && config.getOption<std::string>("last") == "b");
}

static void testFiles(const fs::path& directory)
{
    fs::path       file = directory / "a" / "loaded.conf";
    fs::path       user = directory / "home" / "config" / "vkBasalt.conf";
    ConfigLocation location{file, user, true, {}};
    Options        options = {{"a", "2"}};

    // the mode is kept and there is no temporary file left
    writeTestFile(file, "a = 1\n");
    chmod(file.c_str(), 0664);
    CHECK(saveConfigFile(location, options) == file);
    CHECK(readTestFile(file) == "a = 2\n");
    CHECK(fs::status(file).permissions() == fs::perms(0664) && countFiles(file.parent_path()) == 1);

    // changes of an editor are kept
    writeTestFile(file, "b = 1\na = 1\n");
    saveConfigFile(location, options);
    CHECK(readTestFile(file) == "b = 1\na = 2\n");

    // symlinks stay
    fs::path link = directory / "links" / "link.conf";
    fs::create_directories(link.parent_path());
    fs::create_symlink("../a/loaded.conf", link);
    location.fileName = link;
    CHECK(saveConfigFile(location, {{"a", "3"}}) == link);
    CHECK(fs::is_symlink(link) && readTestFile(file) == "b = 1\na = 3\n");
    CHECK(countFiles(link.parent_path()) == 1 && countFiles(file.parent_path()) == 1);

    // read-only files and directories, also as root
    location.fileName = file;
    chmod(file.c_str(), 0444);
    CHECK(getError(location, options).find("read-only") != std::string::npos);
    chmod(file.c_str(), 0644);
    chmod(file.parent_path().c_str(), 0555);
    CHECK(getError(location, options).find("read-only") != std::string::npos);
    chmod(file.parent_path().c_str(), 0755);
    CHECK(readTestFile(file) == "b = 1\na = 3\n" && !fs::exists(user));

    // a file for all programs is copied, even if it is writable
    location.overridesProfile = false;
    CHECK(saveConfigFile(location, options) == user);
    CHECK(readTestFile(user) == "b = 1\na = 2\n" && readTestFile(file) == "b = 1\na = 3\n");
    fs::remove(user);
    chmod(file.c_str(), 0444);
    CHECK(saveConfigFile(location, options) == user);
    CHECK(readTestFile(user) == "b = 1\na = 2\n" && readTestFile(file) == "b = 1\na = 3\n");
    CHECK((fs::status(user).permissions() & fs::perms::owner_write) != fs::perms::none);

    // but not if there is one already
    CHECK(getError(location, {{"a", "4"}}).find("exists") != std::string::npos);
    CHECK(readTestFile(user) == "b = 1\na = 2\n");
    fs::remove(user);
    fs::create_symlink("missing", user);
    CHECK(getError(location, options).find("exists") != std::string::npos);
    CHECK(fs::is_symlink(user));
    fs::remove_all(directory / "home");
    chmod(file.c_str(), 0644);

    // system-wide files are never changed
    location.systemFileNames = {directory / "missing", file};
    CHECK(saveConfigFile(location, options) == user);
    CHECK(readTestFile(file) == "b = 1\na = 3\n");
    for (const fs::path& name : {file, link})
    {
        location.overridesProfile = true;
        location.fileName          = name;
        CHECK(getError(location, options).find("whole system") != std::string::npos);
    }
    CHECK(readTestFile(file) == "b = 1\na = 3\n");
    fs::remove_all(directory / "home");

    // no file at all
    location = {"", user, false, {}};
    CHECK(saveConfigFile(location, options) == user);
    CHECK(readTestFile(user) == "a = 2\n" && countFiles(user.parent_path()) == 1);
    CHECK(!getError({"", "", false, {}}, options).empty());
    CHECK(!getError({"", file / "directory" / "vkBasalt.conf", false, {}}, options).empty());

    // a loaded file that is gone or not a real file
    CHECK(!getError({directory / "missing", user, true, {}}, options).empty());
    CHECK(!fs::exists(directory / "missing"));
    CHECK(!getError({"/dev/null", user, true, {}}, options).empty());
    CHECK(!getError({directory, user, true, {}}, options).empty());
    fs::remove_all(directory / "home");
}

static void testConfig(const fs::path& directory)
{
    fs::path file = directory / "game" / "vkBasalt.conf";
    fs::path user = directory / "xdg" / "vkBasalt" / "vkBasalt.conf";
    writeTestFile(file, "disabledEffects = smaa\ncasSharpness = 0.4 # note\n");
    unsetenv("VKBASALT_CONFIG_FILE");
    setenv("XDG_CONFIG_HOME", (directory / "xdg").c_str(), 1);
    fs::current_path(directory / "game");

    Config config;
    // the game can do this
    fs::current_path("/");

    config.setOption("casSharpness", "0.8");
    config.setOption("dlsDenoise", "0.1");
    uint64_t           revision = config.getRevision();
    Config::SaveResult result   = config.save({{"disabledEffects", ""}, {"enableOnLaunch", "False"}});
    CHECK(result.error.empty() && result.fileName == file);
    CHECK(readTestFile(file) == "disabledEffects = \ncasSharpness = 0.8 # note\ndlsDenoise = 0.1\nenableOnLaunch = False\n");

    // the saved values are the new original ones, but nothing changes for the effects
    CHECK(config.getChangedOptions().empty() && config.getRevision() == revision);
    CHECK(config.getOption<float>("casSharpness") == 0.8f);
    CHECK(config.getOption<std::vector<std::string>>("disabledEffects").empty());
    config.setOption("casSharpness", "0.2");
    config.resetOption("casSharpness");
    CHECK(config.getOption<float>("casSharpness") == 0.8f);

    // still changed after a failure
    config.setOption("casSharpness", "0.1");
    chmod(file.c_str(), 0444);
    CHECK(!config.save({}).error.empty());
    CHECK(config.getChangedOptions() == Options({{"casSharpness", "0.1"}}));
    CHECK(!fs::exists(user));

    // the environment might be incomplete
    setenv("XDG_CONFIG_HOME", "", 1);
    unsetenv("XDG_DATA_HOME");
    unsetenv("HOME");
    Config homeless;
    CHECK(!homeless.save({{"a", "1"}}).error.empty());

    // Saving creates a profile for this program, which is used from then on. The global file stays as it is.
    setenv("HOME", (directory / "user").c_str(), 1);
    Config created;
    user = directory / "user" / ".config" / "vkBasalt" / "profiles" / "config_file_test.conf";
    CHECK(created.save({{"a", "1"}}).fileName == user);
    created.setOption("a", "2");
    CHECK(created.save({}).fileName == user);
    CHECK(Config().getOption<int32_t>("a") == 2);

    fs::path global = directory / "user" / ".config" / "vkBasalt" / "vkBasalt.conf";
    writeTestFile(global, "a = 3 # note\nb = 4\n");
    CHECK(Config().getOption<int32_t>("a") == 2 && Config().getOption<int32_t>("b") == 0);
    fs::remove(user);
    Config copied;
    CHECK(copied.getOption<int32_t>("a") == 3);
    copied.setOption("a", "5");
    CHECK(copied.save({}).fileName == user);
    CHECK(readTestFile(user) == "a = 5 # note\nb = 4\n" && readTestFile(global) == "a = 3 # note\nb = 4\n");

    // the profiles of other programs don't matter
    fs::rename(user, user.parent_path() / "other.conf");
    CHECK(Config().getOption<int32_t>("a") == 3);

    // a file in the working directory has precedence and is changed itself
    writeTestFile(user, "a = 6\n");
    writeTestFile(directory / "local" / "vkBasalt.conf", "a = 7\n");
    fs::current_path(directory / "local");
    Config local;
    CHECK(local.getOption<int32_t>("a") == 7);
    CHECK(local.save({{"a", "8"}}).fileName == directory / "local" / "vkBasalt.conf");
    CHECK(readTestFile(user) == "a = 6\n");
    fs::current_path("/");
}

// The game might have changed the locale, but the file always contains numbers like 1920.5
static void testCommaLocale(const fs::path& directory)
{
    CommaLocale locale;

    fs::path file = directory / "locale.conf";
    writeTestFile(file, "read = 0.25\nbig = 1234567\nnegative = -1.5e-3\ncomma = 0,25\ngroups = 1.920.000\n");
    setenv("VKBASALT_CONFIG_FILE", file.c_str(), 1);

    Config config;
    CHECK(config.getOption<float>("read") == 0.25f);
    CHECK(config.getOption<float>("big") == 1234567.0f && config.getOption<int32_t>("big") == 1234567);
    CHECK(config.getOption<float>("negative") == -1.5e-3f);
    CHECK(config.getOption<float>("comma", 7.0f) == 7.0f && config.getOption<float>("groups", 7.0f) == 7.0f);

    const std::map<std::string, float> values = {{"a", 0.1f}, {"b", 1920.5f}, {"c", 1234567.0f}, {"d", -1.0f / 3.0f}, {"e", 1e-10f}, {"f", 3e30f}};
    for (const auto& [name, value] : values)
        config.setOption(name, Config::convertToOption(value));
    writeTestFile(file, "");
    CHECK(config.save({}).error.empty());
    CHECK(readTestFile(file) == "a = 0.1\nb = 1920.5\nc = 1234567\nd = -0.33333334\ne = 1e-10\nf = 3e+30\n");

    Config saved;
    for (const auto& [name, value] : values)
        CHECK(saved.getOption<float>(name) == value);
}

// The user has to be told about problems, those are logged as errors
static void testProblems(const fs::path& directory)
{
    std::ostringstream log;
    std::streambuf*    pOldBuffer = std::cerr.rdbuf(log.rdbuf());

    // runs the function and returns what it has logged
    auto getLog = [&log](const auto& function) {
        log.str("");
        function();
        return log.str();
    };
    auto isError = [](const std::string& text, const std::string& part) {
        return text.starts_with("vkBasalt err:") && std::count(text.begin(), text.end(), '\n') == 1 && text.find(part) != std::string::npos;
    };
    std::string result[14];

    fs::path file = directory / "problems" / "vkBasalt.conf";
    fs::path user = directory / "problems" / "home" / ".config" / "vkBasalt" / "vkBasalt.conf";
    fs::create_directories(user); // a directory, not a file
    fs::current_path(directory / "problems");
    unsetenv("XDG_CONFIG_HOME");
    unsetenv("XDG_DATA_HOME");
    unsetenv("VKBASALT_CONFIG_FILE");
    unsetenv("HOME");

    // no file is fine, the search continues after one that can't be read
    result[0] = getLog([] { Config(); });
    setenv("VKBASALT_CONFIG_FILE", "", 1);
    result[1] = getLog([] { Config(); });
    setenv("HOME", (directory / "problems" / "home").c_str(), 1);
    result[2] = getLog([] { Config(); });

    writeTestFile(file, "int = many\nfloat = 0,5\nbool = on\nshader = /path/shader.fx\nchanged = maybe\n");
    setenv("VKBASALT_CONFIG_FILE", (directory / "missing.conf").c_str(), 1);
    std::string found;
    result[3] = getLog([&found] { found = Config().getOption<std::string>("int"); });
    setenv("VKBASALT_CONFIG_FILE", file.c_str(), 1);

    // invalid values, every problem is only reported once
    Config  config;
    int32_t intValue   = 0;
    float   floatValue = 0.0f;
    bool    boolValue  = false;
    result[4]          = getLog([&] { intValue = config.getOption<int32_t>("int", 3); });
    result[5]          = getLog([&] { floatValue = config.getOption<float>("float", 0.25f); });
    result[6]          = getLog([&] { boolValue = config.getOption<bool>("bool", true); });
    result[7]          = getLog([&] { Config(config).getOption<bool>("bool", true); });

    // the path of a shader with the same name as its variable
    result[8] = getLog([&] { config.getOption<float>("shader"); });

    // The overlay sets a value for one shader, that is invalid for another one. Saving it doesn't make it a problem.
    config.setOption("changed", "0.5");
    result[9] = getLog([&] { config.getOption<bool>("changed"); });
    config.save({{"additional", "x"}});
    result[10] = getLog([&] { config.getOption<bool>("changed"); });
    result[11] = getLog([&] { Config(config).getOption<int32_t>("additional"); });
    // it is like any other value at the next start
    result[12] = getLog([] { Config().getOption<bool>("changed"); });
    result[13] = getLog([&] { config.getOption<bool>("autoActivate", true); });

    std::cerr.rdbuf(pOldBuffer);

    CHECK(result[0].empty() && result[1].empty() && result[13].empty());
    CHECK(isError(result[2], "could not read the config file \"" + user.string() + "\""));
    CHECK(isError(result[3], "could not read the config file \"" + (directory / "missing.conf").string() + "\"") && found == "many");
    CHECK(isError(result[4], "invalid value \"many\" for the option int, it has to be an integer. Using the default") && intValue == 3);
    CHECK(isError(result[5], "invalid value \"0,5\" for the option float, it has to be a number. Using the default") && floatValue == 0.25f);
    CHECK(isError(result[6], "invalid value \"on\" for the option bool, it has to be true or false. Using the default") && boolValue);
    CHECK(result[7].empty());
    for (int i : {8, 9, 10, 11})
        CHECK(result[i].starts_with("vkBasalt warn:") && result[i].find("vkBasalt err:") == std::string::npos);
    CHECK(isError(result[12], "invalid value \"0.5\" for the option changed"));
}

int main()
{
    // the problems are caused on purpose
    setenv("VKBASALT_NOTIFY", "0", 1);

    char name[] = "/tmp/config_file_test_XXXXXX";
    CHECK(mkdtemp(name));
    fs::path directory = fs::canonical(name);

    testContent();
    testRoundTrip(directory);
    testFiles(directory);
    testConfig(directory);
    testCommaLocale(directory);
    testProblems(directory);

    fs::current_path("/");
    fs::remove_all(directory);
    return 0;
}
