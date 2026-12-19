/// @file DiligentContactShadowShaders.inl
/// @brief The contact shadow trace, included from
///        DiligentContactShadowPass.cpp. Bindings follow SagaGraphics names:
///        the constants as SagaConstants0, sampled texture slot N as
///        SagaTextureN and storage slot N as SagaStorageN.

namespace ContactShadowShaders
{

// Each texel walks a short ray from the opaque surface towards the sun
// through the scene's depth. The first step that lands behind a surface no
// thicker than the limit casts the shadow, which fades out over the last
// half of the ray so it has no hard end and blends into the shadow map.
// Without a surface the texel stays lit.
static constexpr char kTraceCS[] = R"(
cbuffer SagaConstants0
{
    float4x4 g_Proj;    // view to clip
    float4x4 g_InvProj; // clip to view
    float4 g_TowardsSun; // xyz unit direction to the sun in view space
    float4 g_Size;       // xy size written, zw size of the depth
    float4 g_Trace;      // x steps, y length (m), z thickness (m), w depth texels per texel
};

Texture2D<float>   SagaTexture1;
RWTexture2D<float> SagaStorage2;

float3 ViewPosition(float2 uv, float depth)
{
    float4 view = mul(g_InvProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0));
    return view.xyz / view.w;
}

[numthreads(8, 8, 1)]
void main(uint2 id : SV_DispatchThreadID)
{
    if (any(id >= (uint2)g_Size.xy))
        return;
    const int2 depthSize = int2(g_Size.zw);
    const int2 texel = min(int2((float2(id) + 0.5) * g_Trace.w), depthSize - 1);
    const float depth = SagaTexture1.Load(int3(texel, 0));
    if (depth >= 1.0)
    {
        SagaStorage2[id] = 1.0;
        return;
    }

    const float3 start = ViewPosition((float2(texel) + 0.5) / g_Size.zw, depth);
    const int steps = max(int(g_Trace.x + 0.5), 1);
    float visibility = 1.0;
    for (int i = 1; i <= steps; ++i)
    {
        const float t = float(i) / float(steps);
        const float3 position = start + g_TowardsSun.xyz * (g_Trace.y * t);
        const float4 clip = mul(g_Proj, float4(position, 1.0));
        if (clip.w <= 0.0)
            break;
        const float2 uv = float2(clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5);
        if (any(uv < 0.0) || any(uv > 1.0))
            break;
        const int2 at = min(int2(uv * g_Size.zw), depthSize - 1);
        const float sceneDepth = SagaTexture1.Load(int3(at, 0));
        if (sceneDepth >= 1.0)
            continue;
        const float rayDistance = -position.z;
        const float sceneDistance = -ViewPosition((float2(at) + 0.5) / g_Size.zw, sceneDepth).z;
        // How far the surface on screen lies in front of the ray. A margin
        // that grows with the distance keeps a surface from shadowing itself
        // where one texel covers a long stretch of it.
        const float inFront = rayDistance - sceneDistance;
        const float margin = 0.02 + 0.005 * rayDistance;
        if (inFront > margin && inFront < g_Trace.z + margin)
        {
            visibility = 1.0 - saturate((1.0 - t) * 2.0);
            break;
        }
    }
    SagaStorage2[id] = visibility;
}
)";

} // namespace ContactShadowShaders
