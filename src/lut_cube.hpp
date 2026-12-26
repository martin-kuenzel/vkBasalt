#ifndef LUT_CUBE_HPP_INCLUDED
#define LUT_CUBE_HPP_INCLUDED

#include <array>
#include <vector>
#include <fstream>
#include <string>
#include <iostream>
#include <vector>
#include <unordered_map>
#include <cstdlib>

namespace vkBasalt
{
    /*
       reads .cube files
       returns a vector of bytes
       one byte is one color value
       4 bytes stand for rgba
       the alpha value is always 255

       size will be set according to the size in the file, which can be in [2,256]
       the cube will have the dimentions size * size * size

       so the vector will have a length of size*size*size*4

       the position of a color in the cube is (color - inputMin) * inputScale, 0 is the first and 1 the last point

       See: https://wwwimages2.adobe.com/content/dam/acom/en/products/speedgrade/cc/pdfs/cube-lut-specification-1.0.pdf
    */
    class LutCube
    {
    public:
        std::vector<unsigned char> colorCube;
        int                        size = 0;

        std::array<float, 3> inputMin   = {0.0f, 0.0f, 0.0f};
        std::array<float, 3> inputScale = {1.0f, 1.0f, 1.0f};

        // Throws a std::runtime_error if the file can't be used

        LutCube(const std::string& file);
        LutCube();

    private:
        std::array<float, 3> domainMin = {0.0f, 0.0f, 0.0f};
        std::array<float, 3> domainMax = {1.0f, 1.0f, 1.0f};

        // the colors as in the file, the domain can come after them
        std::vector<std::array<float, 3>> colors;

        void parseLine(std::string line);

        // splits a tripel of floats
        void splitTripel(std::string tripel, float& x, float& y, float& z);

        // fills colorCube, inputMin and inputScale
        void convertColors();

        // returns the text without leading whitespace
        std::string skipWhiteSpace(std::string text);
    };

} // namespace vkBasalt
#endif // LUT_CUBE_HPP_INCLUDED
