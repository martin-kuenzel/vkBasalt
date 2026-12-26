#version 450

layout(set=0, binding=0) uniform sampler2D img;
layout(set=1, binding=0) uniform sampler3D lut;

//Only works with cubes not with cuboids
layout(constant_id = 0) const int lutSize = 32;
layout(constant_id = 1) const int flipGB = 0;
//The range of colors that the cube covers, the sampler clamps all others to its border
layout(constant_id = 2) const float inputMinR = 0.0;
layout(constant_id = 3) const float inputMinG = 0.0;
layout(constant_id = 4) const float inputMinB = 0.0;
layout(constant_id = 5) const float inputScaleR = 1.0;
layout(constant_id = 6) const float inputScaleG = 1.0;
layout(constant_id = 7) const float inputScaleB = 1.0;

layout(location = 0) in vec2 textureCoord;
layout(location = 0) out vec4 fragColor;

#define textureLod0Offset(img, coord, offset) textureLodOffset(img, coord, 0.0f, offset)
#define textureLod0(img, coord) textureLod(img, coord, 0.0f)

void main()
{
    vec4 color;
    if(flipGB != 0)
    {
        color = textureLod0(img,textureCoord).rbga;
    }
    else
    {
        color = textureLod0(img,textureCoord);
    }

    //see https://developer.nvidia.com/gpugems/GPUGems2/gpugems2_chapter24.html
    vec3 scale = (vec3(lutSize) - 1.0) / vec3(lutSize);
    vec3 offset = 1.0 / (2.0 * vec3(lutSize));

    vec3 position = (color.rgb - vec3(inputMinR, inputMinG, inputMinB)) * vec3(inputScaleR, inputScaleG, inputScaleB);

    fragColor = vec4(textureLod0(lut, scale * position + offset).rgb, color.a);
}
