#include "common.fxh"

texture SavedTex
{
    Width  = BUFFER_WIDTH;
    Height = BUFFER_HEIGHT;
};
sampler Saved
{
    Texture = SavedTex;
};

float4 ShowPS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target
{
    return tex2D(Saved, texcoord);
}

technique Before
{
    pass
    {
        VertexShader = PostProcessVS;
        PixelShader  = CopyPS;
        RenderTarget = SavedTex;
    }
}

technique After
{
    pass
    {
        VertexShader = PostProcessVS;
        PixelShader  = ShowPS;
    }
}
