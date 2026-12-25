#version 450

layout(set=0, binding=0) uniform sampler2D img;

// the colors are sRGB, they have to be converted if the output does it again
layout(constant_id = 0) const int convertToLinear = 0;

layout(location = 0) in vec2 textureCoord;
layout(location = 1) in vec4 color;
layout(location = 0) out vec4 fragColor;

void main()
{
    fragColor = color * texture(img, textureCoord);
    if(convertToLinear != 0)
    {
        fragColor.rgb = mix(fragColor.rgb / 12.92, pow((fragColor.rgb + 0.055) / 1.055, vec3(2.4)), greaterThan(fragColor.rgb, vec3(0.04045)));
    }
}
