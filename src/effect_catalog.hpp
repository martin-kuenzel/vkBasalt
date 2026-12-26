#ifndef EFFECT_CATALOG_HPP_INCLUDED
#define EFFECT_CATALOG_HPP_INCLUDED

#include <map>
#include <string>
#include <vector>

#include "config.hpp"

namespace vkBasalt
{
    // Whether it is an effect of vkBasalt itself and not a ReShade shader
    bool isBuiltinEffect(const std::string& name);

    // Knows all effects that can be used: the built-in ones, the shaders that have an option in the config
    // and the ones that are in the reshadeIncludePath. The files are only searched when it is created.
    class EffectCatalog
    {
    public:
        explicit EffectCatalog(Config& config);

        // The built-in effects come first, both parts are sorted. All of the names can be written to the effects option.
        const std::vector<std::string>& getNames() const;

        // The path of a ReShade shader, also works for names that are not listed because their file already is.
        // Empty if it is a built-in effect or unknown. The file might not exist if that is what the config contains.
        std::string getShaderFile(const std::string& name) const;

        // The options of the config that contain paths. A uniform with the same name must not overwrite them.
        // Other names are fine, e.g. Vibrance can be a number if Vibrance.fx is in the reshadeIncludePath.
        const std::vector<std::string>& getPathOptions() const;

    private:
        std::vector<std::string>           names;
        std::vector<std::string>           pathOptions;
        std::map<std::string, std::string> shaderFiles;
    };
} // namespace vkBasalt

#endif // EFFECT_CATALOG_HPP_INCLUDED
