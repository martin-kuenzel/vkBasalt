#include "lut_cube.hpp"

#include <cctype>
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

    static unsigned char toByte(float value, float min, float max)
    {
        // values that don't fit into a byte must not be converted
        if (!(value / (max - min) > 0.0f)) // also true for nan
            return 0;
        if (value / (max - min) >= 1.0f)
            return 255;
        return (unsigned char) 255 * (value / (max - min));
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

            colorCube = std::vector<unsigned char>(size * size * size * 4, 255);
            return;
        }
        if (line.starts_with("DOMAIN_MIN"))
        {
            line = line.substr(10);
            splitTripel(line, minX, minY, minZ);
            return;
        }
        if (line.starts_with("DOMAIN_MAX"))
        {
            line = line.substr(10);
            splitTripel(line, maxX, maxY, maxZ);
            return;
        }
        if (startsWithNumber(line))
        {
            if (size == 0)
                throw std::logic_error("color before LUT_3D_SIZE");

            float         x, y, z;
            unsigned char outX, outY, outZ;
            splitTripel(line, x, y, z);
            clampTripel(x, y, z, outX, outY, outZ);
            writeColor(currentX, currentY, currentZ, outX, outY, outZ);
            if (currentX != size - 1)
            {
                currentX++;
            }
            else if (currentY != size - 1)
            {
                currentY++;
                currentX = 0;
            }
            else if (currentZ != size - 1)
            {
                currentZ++;
                currentX = 0;
                currentY = 0;
            }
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

    void LutCube::clampTripel(float x, float y, float z, unsigned char& outX, unsigned char& outY, unsigned char& outZ)
    {
        outX = toByte(x, minX, maxX);
        outY = toByte(y, minY, maxY);
        outZ = toByte(z, minZ, maxZ);
    }

    void LutCube::writeColor(int x, int y, int z, unsigned char r, unsigned char g, unsigned char b)
    {
        static const int colorSize = 4; // 4 bytes per point in the cube, rgba

        int locationR = (((z * size) + y) * size + x) * colorSize;

        colorCube[locationR + 0] = r;
        colorCube[locationR + 1] = g;
        colorCube[locationR + 2] = b;
    }
} // namespace vkBasalt
