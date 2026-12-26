#include "reshade/effect_parser.hpp"
#include "reshade/effect_codegen.hpp"
#include "reshade/effect_preprocessor.hpp"
#include "game_locale.hpp"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#define CHECK(condition) \
    if (!(condition)) \
    { \
        std::cerr << __FILE__ << ":" << __LINE__ << ": " << #condition << std::endl; \
        std::exit(1); \
    }

using namespace reshadefx;

// All semantics and names that are converted to upper case, with a lower case i
static const char* const shader = R"(
texture ColorTex : Color;
texture ImageTex : Image;
sampler Image
{
    Texture   = ImageTex;
    MinFilter = Point;
    MagFilter = Linear;
    AddressU  = Mirror;
};

struct Varyings
{
    float4 position : SV_Position;
    float2 texcoord : MyUniqueCoord;
};

Varyings MainVS(uint id : SV_VertexID)
{
    Varyings result;
    result.texcoord = float2(id == 2 ? 2.0 : 0.0, id == 1 ? 2.0 : 0.0);
    result.position = float4(result.texcoord * 2.0 - 1.0, 0.0, 1.0);
    return result;
}

float4 VertexPS(float4 position : SV_POSITION, float2 texcoord : MYUNIQUECOORD) : SV_Target
{
    return tex2D(Image, texcoord);
}

float4 PositionVS(uint id : SV_VertexId) : Position
{
    return float4(id, 0.0, 0.0, 1.0);
}

technique Test
{
    pass
    {
        VertexShader      = MainVS;
        PixelShader       = VertexPS;
        BlendEnable       = true;
        BlendOp           = Min;
        DestBlend         = InvSrcAlpha;
        PrimitiveTopology = LineStrip;
    }
    pass
    {
        VertexShader = PositionVS;
        PixelShader  = VertexPS;
    }
}
)";

static module compile()
{
    preprocessor preprocessor;
    CHECK(preprocessor.append_string(shader));

    parser                   parser;
    std::unique_ptr<codegen> codegen(create_codegen_spirv(true, true, true, true));
    if (!parser.parse(std::move(preprocessor.output()), codegen.get()))
    {
        std::cerr << parser.errors() << std::endl;
        std::exit(1);
    }

    module result;
    codegen->write_result(result);
    return result;
}

// Built-in variables, locations and so on, in the order of the module and without the ids.
// The complete code can't be compared, the compiler doesn't always reuse equal constants.
static std::vector<uint32_t> getDecorations(const module& module)
{
    constexpr uint32_t    opDecorate = 71;
    std::vector<uint32_t> result;
    for (size_t i = 5; i < module.spirv.size();)
    {
        size_t length = module.spirv[i] >> 16;
        CHECK(length > 0 && i + length <= module.spirv.size());
        if ((module.spirv[i] & 0xFFFF) == opDecorate)
            result.insert(result.end(), module.spirv.begin() + i + 2, module.spirv.begin() + i + length);
        i += length;
    }
    return result;
}

static void checkNames(const module& module)
{
    CHECK(module.textures.size() == 2 && module.textures[0].semantic == "COLOR" && module.textures[1].semantic == "IMAGE");
    CHECK(module.samplers.size() == 1 && module.samplers[0].filter == texture_filter::min_point_mag_mip_linear);
    CHECK(module.samplers[0].address_u == texture_address_mode::mirror);

    CHECK(module.techniques.size() == 1 && module.techniques[0].passes.size() == 2);
    const pass_info& pass = module.techniques[0].passes[0];
    CHECK(pass.blend_op == pass_blend_op::min && pass.dest_blend == pass_blend_func::inv_src_alpha);
    CHECK(pass.topology == primitive_topology::line_strip);
}

// The game might have changed the locale
static void testTurkishLocale(const module& expected)
{
    TurkishLocale locale;
    module        turkish = compile();
    checkNames(turkish);
    CHECK(!getDecorations(expected).empty() && getDecorations(turkish) == getDecorations(expected));
}

int main()
{
    module normal = compile();
    checkNames(normal);
    testTurkishLocale(normal);
    return 0;
}
