#include "effect_catalog.hpp"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <set>
#include <system_error>
#include <tuple>

#include "effect_settings.hpp"
#include "logger.hpp"

namespace vkBasalt
{
    namespace
    {
        namespace fs = std::filesystem;

        // Limits for values like "/"
        constexpr size_t maxShaderDepth   = 4;
        constexpr size_t maxShaderEntries = 10000;

        // The game might have changed the locale, so std::tolower isn't used
        std::string toLowerCase(std::string text)
        {
            for (char& c : text)
            {
                if (c >= 'A' && c <= 'Z')
                    c += 'a' - 'A';
            }
            return text;
        }

        bool isShaderName(const std::string& fileName)
        {
            return fileName.size() >= 3 && toLowerCase(fileName.substr(fileName.size() - 3)) == ".fx";
        }

        bool isRegularFile(const std::string& fileName)
        {
            std::error_code error;
            return fs::is_regular_file(fileName, error);
        }

        std::string getCanonicalPath(const std::string& fileName)
        {
            std::error_code error;
            std::string     path = fs::canonical(fileName, error).string();
            return error ? fileName : path;
        }

        bool isBuiltinName(const std::string& name)
        {
            static const char* const builtins[] = {"cas", "deband", "dls", "fxaa", "lut", "smaa"};
            return std::find(std::begin(builtins), std::end(builtins), name) != std::end(builtins);
        }

        // Whether a shader can have this name in the effects option
        bool isUsableName(const std::string& name)
        {
            if (name.empty() || name.front() == ' ' || name.back() == ' ' || isBuiltinName(name) || isReservedOption(name))
                return false;
            return std::none_of(name.begin(), name.end(), [](unsigned char c) { return c == ':' || c == '"' || c < 0x20 || c == 0x7f; });
        }

        struct FoundShader
        {
            size_t      depth;
            std::string path;
            std::string name;

            bool operator<(const FoundShader& other) const
            {
                return std::tie(depth, path) < std::tie(other.depth, other.path);
            }
        };

        // Follows symlinks to files, but not the ones to directories. The result starts with the files of the directory itself.
        std::vector<FoundShader> findShaders(const std::string& directory)
        {
            std::vector<FoundShader> shaders;
            std::vector<fs::path>    directories = {directory};

            size_t entries      = 0;
            bool   limitReached = false;
            for (size_t depth = 0; !directories.empty(); depth++)
            {
                std::vector<fs::path> subdirectories;
                for (const fs::path& current : directories)
                {
                    std::error_code error;
                    for (fs::directory_iterator it(current, error), end; !error && it != end; it.increment(error))
                    {
                        if (++entries > maxShaderEntries)
                        {
                            limitReached = true;
                            break;
                        }

                        std::string     fileName = it->path().filename().string();
                        std::error_code entryError;
                        if (it->symlink_status(entryError).type() == fs::file_type::directory)
                        {
                            // e.g. .git
                            if (fileName[0] != '.')
                                subdirectories.push_back(it->path());
                        }
                        else if (isShaderName(fileName) && it->is_regular_file(entryError))
                        {
                            shaders.push_back({depth, it->path().string(), fileName.substr(0, fileName.size() - 3)});
                        }
                    }

                    if (error && depth == 0)
                        Logger::warn("can't search for shaders in " + directory + ": " + error.message());
                    else if (error)
                        Logger::debug("can't search for shaders in " + current.string() + ": " + error.message());
                    if (entries > maxShaderEntries)
                        break;
                }

                if (entries > maxShaderEntries)
                    break;
                if (depth == maxShaderDepth && !subdirectories.empty())
                {
                    limitReached = true;
                    break;
                }
                directories = std::move(subdirectories);
            }

            if (limitReached)
                Logger::warn("reshadeIncludePath contains too many files or directories, not all of them were searched for shaders: " + directory);
            std::sort(shaders.begin(), shaders.end());
            return shaders;
        }
    } // namespace

    EffectCatalog::EffectCatalog(Config& config)
    {
        std::set<std::string> listedFiles;
        std::set<std::string> shaderNames;

        std::map<std::string, std::string> missingFiles;
        for (const auto& [option, value] : config.getOptions())
        {
            bool isShader = isShaderName(value);
            if (isReservedOption(option) || (!isShader && value.find('/') == std::string::npos))
                continue;
            pathOptions.push_back(option);
            if (isBuiltinName(option))
                continue;

            if (!isRegularFile(value))
            {
                missingFiles[option] = value;
                continue;
            }
            // files with another extension only work if they are in the effects option
            shaderFiles[option] = value;
            if (isShader && isUsableName(option))
            {
                shaderNames.insert(option);
                listedFiles.insert(getCanonicalPath(value));
            }
        }

        std::string includePath = config.getOption<std::string>("reshadeIncludePath");
        if (!includePath.empty())
        {
            for (const FoundShader& shader : findShaders(includePath))
            {
                if (!isUsableName(shader.name) || !shaderFiles.try_emplace(shader.name, shader.path).second)
                    continue;
                if (listedFiles.insert(getCanonicalPath(shader.path)).second)
                    shaderNames.insert(shader.name);
            }
        }
        // so that the error message contains the path
        shaderFiles.insert(missingFiles.begin(), missingFiles.end());

        names.assign(shaderNames.begin(), shaderNames.end());
        std::stable_sort(names.begin(), names.end(), [](const auto& a, const auto& b) { return toLowerCase(a) < toLowerCase(b); });

        std::vector<std::string> builtins = {"cas", "deband", "dls", "fxaa"};
        if (isRegularFile(config.getOption<std::string>("lutFile")))
            builtins.push_back("lut");
        builtins.push_back("smaa");
        names.insert(names.begin(), builtins.begin(), builtins.end());
        Logger::debug("found " + std::to_string(shaderNames.size()) + " ReShade effects");
    }

    const std::vector<std::string>& EffectCatalog::getNames() const
    {
        return names;
    }

    std::string EffectCatalog::getShaderFile(const std::string& name) const
    {
        auto found = shaderFiles.find(name);
        return found != shaderFiles.end() ? found->second : "";
    }

    const std::vector<std::string>& EffectCatalog::getPathOptions() const
    {
        return pathOptions;
    }
} // namespace vkBasalt
