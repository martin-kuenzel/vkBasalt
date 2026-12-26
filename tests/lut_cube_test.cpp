#include "lut_cube.hpp"
#include "comma_locale.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include <unistd.h>

#define CHECK(condition) \
    if (!(condition)) \
    { \
        std::cerr << __FILE__ << ":" << __LINE__ << ": " << #condition << std::endl; \
        std::exit(1); \
    }

using namespace vkBasalt;
namespace fs = std::filesystem;

using Bytes = std::vector<unsigned char>;

static fs::path cubeFile;

static LutCube readCube(const std::string& content)
{
    std::ofstream(cubeFile, std::ios::binary) << content;
    return LutCube(cubeFile.string());
}

static std::string getError(const std::string& content)
{
    try
    {
        readCube(content);
    }
    catch (const std::runtime_error& e)
    {
        return e.what();
    }
    return "";
}

// The first color of a cube that starts with this line, the other colors have to stay at their place
static Bytes firstColor(const std::string& line, const std::string& header = "")
{
    LutCube cube = readCube(header + "LUT_3D_SIZE 2\n" + line + "\n0.2 0.4 0.6\n");
    CHECK(cube.colorCube.size() == 32);
    if (header.empty())
        CHECK((Bytes(cube.colorCube.begin() + 4, cube.colorCube.begin() + 8) == Bytes{51, 102, 153, 255}));
    return Bytes(cube.colorCube.begin(), cube.colorCube.begin() + 4);
}

static const std::string normalColors = "0 0 0\n"
                                        "1.0 0.1 0.2\n"
                                        "0.25 0.999 0.5\n"
                                        "0.9 0.8 0.00390625\n"
                                        "0.123456 0.654321 1e-3\n"
                                        "0.7 0.3 0.6\n"
                                        "0.0039 0.004 0.99999\n"
                                        "1 1 1\n";

// the bytes from before the parser was changed
static const Bytes normalCube = {0,  0,   0, 255, 255, 25, 51,  255, 63, 254, 127, 255, 229, 204, 0,   255,
                                 31, 166, 0, 255, 178, 76, 153, 255, 0,  1,   254, 255, 255, 255, 255, 255};

static void testNormalFile()
{
    LutCube cube = readCube("# comment\nTITLE \"test\"\n\nLUT_3D_SIZE 2\nDOMAIN_MIN 0.0 0.0 0.0\nDOMAIN_MAX 1.0 1.0 1.0\n\n" + normalColors);
    CHECK(cube.size == 2);
    CHECK(cube.colorCube == normalCube);

    // too few colors, the others stay white
    CHECK(readCube("LUT_3D_SIZE 2\n0 0 0").colorCube.size() == 32);
    CHECK(readCube("LUT_3D_SIZE 2\n0 0 0").colorCube[4] == 255);
}

static void testWhiteSpace()
{
    std::string text = "  # LUT_3D_SIZE 5\n\t LUT_3D_SIZE\t2 \n \t\n  DOMAIN_MIN 0 0 0\n\tDOMAIN_MAX\t1\t1  1\t\n";
    for (char c : normalColors)
        text += c == ' ' ? std::string("\t ") : (c == '\n' ? std::string(" \n \t") : std::string(1, c));
    CHECK(readCube(text).colorCube == normalCube);

    std::string windowsText;
    for (char c : text)
        windowsText += c == '\n' ? std::string("\r\n") : std::string(1, c);
    CHECK(readCube(windowsText).colorCube == normalCube);

    CHECK(readCube("\xEF\xBB\xBFLUT_3D_SIZE 2\n" + normalColors).colorCube == normalCube);
}

static void testNumbers()
{
    CHECK((firstColor("-0.1 0.5 0.5") == Bytes{0, 127, 127, 255}));
    CHECK((firstColor("-1.5e-05 -0 1") == Bytes{0, 0, 255, 255}));
    CHECK((firstColor("+0.5 +.5 +1") == Bytes{127, 127, 255, 255}));
    CHECK((firstColor(".5 .25 -.5") == Bytes{127, 63, 0, 255}));
    CHECK((firstColor("  0.5 0.5 0.5") == Bytes{127, 127, 127, 255}));
    CHECK((firstColor("0.5, 0.5, 0.5") == Bytes{127, 127, 127, 255}));
    CHECK((firstColor("-0.5, 0.5, 0.5") == Bytes{0, 127, 127, 255}));
    CHECK((firstColor("\t-.5 0.5 0.5") == Bytes{0, 127, 127, 255}));
}

static void testOutOfRange()
{
    CHECK((firstColor("1.01 2 1000") == Bytes{255, 255, 255, 255}));
    CHECK((firstColor("-1 -300 -1e30") == Bytes{0, 0, 0, 255}));
    CHECK((firstColor("1e30 1e99 1e-99") == Bytes{255, 255, 0, 255}));
    CHECK((firstColor("nan inf -inf") == Bytes{0, 255, 0, 255}));
    CHECK((firstColor("-nan 0.5 0.5") == Bytes{0, 127, 127, 255}));

    // the domain scales the colors
    CHECK((firstColor("0.5 1 4", "DOMAIN_MAX 2 2 2\n") == Bytes{63, 127, 255, 255}));
    // an empty domain
    CHECK((firstColor("0 1 -1", "DOMAIN_MIN 1 1 1\n") == Bytes{0, 255, 0, 255}));
}

static void testIgnoredLines()
{
    CHECK(readCube("TITLE \"DOMAIN_MIN LUT_3D_SIZE DOMAIN_MAX\"\nLUT_3D_INPUT_RANGE 0.0 1.0\nLUT_3D_SIZE 2\nUNKNOWN -1 2 3\n"
                   "-----\n- text\n.text\n+\ninfo\nnano 1 2\n"
                   + normalColors)
              .colorCube
          == normalCube);
}

// The game might have changed the locale
static void testCommaLocale()
{
    CommaLocale locale;
    const bool  isActive = CommaLocale::isActive();

    testNormalFile();
    testWhiteSpace();
    testNumbers();
    testOutOfRange();
    CHECK((firstColor("1,5 0.5 0.5") == firstColor("1 0.5 0.5")));

    // it has to stay the same for the game
    CHECK(CommaLocale::isActive() == isActive);
}

static void testInvalidFiles()
{
    const std::string line2 = "line 2 of the lut file is invalid";
    for (const char* line :
         {"0.1", "0.1 0.2", "0.1 0.2 ", "-0.1\t0.2\t\r", " .5", "0.1 a 0.3", "0.1 0.2 #", "DOMAIN_MIN", "DOMAIN_MAX 1 1", "LUT_3D_SIZE x"})
        CHECK(getError("LUT_3D_SIZE 2\n" + std::string(line) + "\n") == line2);

    CHECK(getError("-0.1 0.2 0.3\n") == "line 1 of the lut file is invalid");
    CHECK(getError("LUT_3D_SIZE 1\n") == "line 1 of the lut file is invalid");
    CHECK(getError("LUT_3D_SIZE 257\n") == "line 1 of the lut file is invalid");
    CHECK(getError("") == "the lut file has no LUT_3D_SIZE");
    CHECK(getError("TITLE \"LUT_3D_SIZE 2\"\n") == "the lut file has no LUT_3D_SIZE");
}

int main()
{
    cubeFile = fs::temp_directory_path() / ("vkbasalt_lut_cube_test_" + std::to_string(getpid()) + ".cube");

    testCommaLocale();
    testNormalFile();
    testWhiteSpace();
    testNumbers();
    testOutOfRange();
    testIgnoredLines();
    testInvalidFiles();

    fs::remove(cubeFile);
    return 0;
}
