#include "common.fxh"

uniform float Strength <
    ui_type = "slider";
> = 0.5;

float4 MainPS(float4 position : SV_Position, float2 texcoord : TEXCOORD) : SV_Target
{
    return lerp(tex2D(BackBuffer, texcoord), 1.0, Strength);
}

technique Good
{
    pass
    {
        VertexShader = PostProcessVS;
        PixelShader  = MainPS;
    }
}

// only the first technique is used, so this one doesn't matter
technique Other
{
    pass
    {
        VertexShader = PostProcessVS;
        PixelShader  = CopyPS;
    }
}
