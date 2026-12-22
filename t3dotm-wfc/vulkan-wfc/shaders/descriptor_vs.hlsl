struct VOut { float4 pos : SV_Position; [[vk::location(0)]] float2 uv : TEXCOORD0; };
VOut main(uint id : SV_VertexID) {
    VOut o;
    float2 p = float2((float)((id << 1) & 2), (float)(id & 2));
    o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = p;
    return o;
}
