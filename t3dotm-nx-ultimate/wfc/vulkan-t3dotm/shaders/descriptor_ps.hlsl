[[vk::binding(0, 0)]] Texture2D<float4> g_Tex;
[[vk::binding(0, 1)]] SamplerState g_Samp;
struct Tint { float4 tint; };
[[vk::binding(0, 4)]] ConstantBuffer<Tint> g_Ubo;
float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target {
    return g_Tex.Sample(g_Samp, uv) * g_Ubo.tint;
}
