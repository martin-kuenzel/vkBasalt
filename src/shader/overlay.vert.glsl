#version 450

layout(push_constant) uniform PushConstants
{
    vec2 scale;
    vec2 translate;
} pc;

layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inTextureCoord;
layout(location = 2) in vec4 inColor;

layout(location = 0) out vec2 textureCoord;
layout(location = 1) out vec4 color;

void main()
{
    textureCoord = inTextureCoord;
    color        = inColor;
    gl_Position  = vec4(inPosition * pc.scale + pc.translate, 0.0, 1.0);
}
