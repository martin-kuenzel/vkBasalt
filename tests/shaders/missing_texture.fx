#include "common.fxh"

texture ImageTex <
    source = "missing.png";
>
{
    Width  = 16;
    Height = 16;
};
sampler Image
{
    Texture = ImageTex;
};

float4 MainPS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target
{
    return tex2D(Image, texcoord);
}

technique MissingTexture
{
    pass
    {
        VertexShader = PostProcessVS;
        PixelShader  = MainPS;
    }
}
