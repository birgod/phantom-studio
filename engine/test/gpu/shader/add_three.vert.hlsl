// A triangle over the whole target, as large as a texture says: 1 is all of it.

Texture2D<float4> sizes : register(t0, space0);
SamplerState sizesSampler : register(s0, space0);

float4 main(uint vertex : SV_VertexID) : SV_Position
{
    const float2 place = float2((vertex << 1) & 2, vertex & 2) * 2.0 - 1.0;
    const float size = sizes.SampleLevel(sizesSampler, float2(0.5, 0.5), 0).r;
    return float4(place * size, 0.0, 1.0);
}
