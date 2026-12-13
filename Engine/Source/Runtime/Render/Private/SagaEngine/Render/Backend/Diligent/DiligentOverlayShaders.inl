/// @file DiligentOverlayShaders.inl
/// @brief Embedded HLSL shader source for generic overlay rendering.

static constexpr const char* kOverlayVS = R"(
cbuffer OverlayCB : register(b0)
{
    float2 Scale;
    float2 Translate;
};

struct VS_INPUT
{
    float2 pos : ATTRIB0;
    float2 uv  : ATTRIB1;
    float4 col : ATTRIB2;
};

struct PS_INPUT
{
    float4 pos : SV_POSITION;
    float4 col : COLOR0;
    float2 uv  : TEXCOORD0;
};

void main(in VS_INPUT input, out PS_INPUT output)
{
    output.pos = float4(input.pos * Scale + Translate, 0.0, 1.0);
    output.col = input.col;
    output.uv  = input.uv;
}
)";

static constexpr const char* kOverlayPS = R"(
Texture2D    g_Texture : register(t0);
SamplerState g_Texture_sampler : register(s0);

struct PS_INPUT
{
    float4 pos : SV_POSITION;
    float4 col : COLOR0;
    float2 uv  : TEXCOORD0;
};

float4 main(in PS_INPUT input) : SV_Target
{
    float4 color = input.col * g_Texture.Sample(g_Texture_sampler, input.uv);
#if OVERLAY_SRGB_TARGET
    // Decode the tinted UI sample exactly once. Coverage is already linear.
    float3 low = color.rgb / 12.92;
    float3 high = pow((color.rgb + 0.055) / 1.055, 2.4);
    color.rgb = lerp(low, high, step(0.04045, color.rgb));
#endif
    return color;
}
)";
