#include "lut_cube.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

#include <locale.h>

namespace vkBasalt
{
    static const std::string whiteSpace = " \t\r";

    // Like std::strtof, but the decimal separator is always a point. The locale of the game is only replaced for this thread.
    static float parseFloat(const char* text, char** end)
    {
        static const locale_t cLocale = newlocale(LC_ALL_MASK, "C", nullptr);

        locale_t gameLocale = uselocale(cLocale);
        float    value      = std::strtof(text, end);
        uselocale(gameLocale);
        return value;
    }

    // Everything else that isn't a keyword is ignored, also text like "---" or "info"
    static bool startsWithNumber(const std::string& line)
    {
        if (line[0] >= '0' && line[0] <= '9')
            return true;

        // -1, +1, .5, but also nan and inf
        char* end;
        parseFloat(line.c_str(), &end);
        return end != line.c_str() && !std::isalpha((unsigned char) *end);
    }

    static unsigned char toByte(float value)
    {
        // values that don't fit into a byte must not be converted
        if (!(value > 0.0f)) // also true for nan
            return 0;
        if (value >= 1.0f)
            return 255;
        return (unsigned char) 255 * value;
    }

    LutCube::LutCube()
    {
    }
    LutCube::LutCube(const std::string& file)
    {
        std::ifstream cubeStream(file);
        if (!cubeStream.good())
        {
            throw std::runtime_error("can't read the lut file " + file);
        }

        std::string line;
        int         lineNumber = 0;

        while (std::getline(cubeStream, line))
        {
            lineNumber++;
            if (lineNumber == 1 && line.starts_with("\xEF\xBB\xBF")) // byte order mark of UTF-8
                line = line.substr(3);

            try
            {
                parseLine(line);
            }
            catch (const std::logic_error&) // not a number
            {
                throw std::runtime_error("line " + std::to_string(lineNumber) + " of the lut file is invalid");
            }
        }

        if (size == 0)
            throw std::runtime_error("the lut file has no LUT_3D_SIZE");

        convertColors();
    }
    void LutCube::parseLine(std::string line)
    {
        line = skipWhiteSpace(line);
        if (line.empty() || line[0] == '#')
        {
            return;
        }
        if (line.starts_with("LUT_3D_SIZE"))
        {
            line = line.substr(11);
            line = skipWhiteSpace(line);
            size = std::stoi(line);
            if (size < 2 || size > 256)
                throw std::out_of_range("LUT_3D_SIZE");

            colors.clear();
            colors.reserve(size * size * size);
            return;
        }
        if (line.starts_with("DOMAIN_MIN"))
        {
            line = line.substr(10);
            splitTripel(line, domainMin[0], domainMin[1], domainMin[2]);
            return;
        }
        if (line.starts_with("DOMAIN_MAX"))
        {
            line = line.substr(10);
            splitTripel(line, domainMax[0], domainMax[1], domainMax[2]);
            return;
        }
        if (line.starts_with("LUT_3D_INPUT_RANGE")) // the domain in files of Resolve, one minimum and maximum for all channels
        {
            float unused, min, max;
            splitTripel("0 " + line.substr(18), unused, min, max);
            domainMin = {min, min, min};
            domainMax = {max, max, max};
            return;
        }
        if (startsWithNumber(line))
        {
            if (size == 0)
                throw std::logic_error("color before LUT_3D_SIZE");

            std::array<float, 3> color;
            splitTripel(line, color[0], color[1], color[2]);
            if (colors.size() < (size_t) (size * size * size))
                colors.push_back(color);
            else // too many colors
                colors.back() = color;
            return;
        }
    }

    std::string LutCube::skipWhiteSpace(std::string text)
    {
        while (text.size() > 0 && whiteSpace.find(text[0]) != std::string::npos)
        {
            text = text.substr(1);
        }
        return text;
    }

    void LutCube::splitTripel(std::string tripel, float& x, float& y, float& z)
    {
        for (float* value : {&x, &y, &z})
        {
            tripel = skipWhiteSpace(tripel);

            // unlike std::stof, this doesn't fail if the number is too small or too big for a float
            char* end;
            *value = parseFloat(tripel.c_str(), &end);
            if (end == tripel.c_str())
                throw std::invalid_argument("not a number");

            size_t after = tripel.find_first_of(whiteSpace);
            tripel       = after == std::string::npos ? "" : tripel.substr(after);
        }
    }

    void LutCube::convertColors()
    {
        std::array<float, 3> scale;
        for (int i = 0; i < 3; i++)
        {
            scale[i] = 1.0f / (domainMax[i] - domainMin[i]);
            if (!(scale[i] > 0.0f) || !std::isfinite(scale[i])) // also true for nan
                throw std::runtime_error("the domain of the lut file is invalid, the maximum has to be greater than the minimum");
        }

        // The domain is the range of the input, the colors of the table are 0 to 1. But there are also files with a table in the units of
        // the domain, e.g. both 0 to 255. They are recognized by a color and a domain above 2. Smaller colors can be an ordinary overshoot,
        // and a table in units like 0 to 255 without a color above 2 would be black.
        static const float maxOvershoot = 2.0f;

        float maxColor = 0.0f;
        for (const auto& color : colors)
        {
            for (float value : color)
            {
                if (std::isfinite(value))
                    maxColor = std::max(maxColor, value);
            }
        }
        bool colorsInDomain = maxColor > maxOvershoot && *std::max_element(domainMax.begin(), domainMax.end()) > maxOvershoot;

        if (!colorsInDomain)
        {
            inputMin   = domainMin;
            inputScale = scale;
        }

        // missing colors are white
        colorCube = std::vector<unsigned char>(size * size * size * 4, 255);
        for (size_t i = 0; i < colors.size(); i++)
        {
            for (int j = 0; j < 3; j++)
            {
                float value          = colors[i][j];
                colorCube[i * 4 + j] = toByte(colorsInDomain ? (value - domainMin[j]) / (domainMax[j] - domainMin[j]) : value);
            }
        }
        colors.clear();
        colors.shrink_to_fit();
    }
} // namespace vkBasalt
