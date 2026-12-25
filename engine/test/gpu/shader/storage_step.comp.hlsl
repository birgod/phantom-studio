// Goes on from a level of one 3D texture into another: what is `shift` cells
// further on, and `add` more.

Texture3D<float4> from : register(t0, space0);
SamplerState fromSampler : register(s0, space0);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> to : register(u0, space1);

cbuffer Step : register(b0, space2)
{
    float3 shift;
    float level;
    float4 add;
};

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    uint3 size;
    to.GetDimensions(size.x, size.y, size.z);
    if (any(cell >= size))
        return;
    const float3 place = (float3(cell) + 0.5 + shift) / float3(size);
    to[cell] = from.SampleLevel(fromSampler, place, level) + add;
}
