// Writes the air of a volume (PhVolumeSolver::flow) into a buffer, for
// air_field.hlsli to read: in the middle of each cell, from the middles of its
// sides.

Texture3D<float4> flowMap : register(t0, space0);
SamplerState flowSampler : register(s0, space0);
RWByteAddressBuffer fields : register(u0, space1);

cbuffer Air : register(b0, space2)
{
    uint3 cells;
    uint at; // where it begins, in bytes
    float cell;
    // One by one: Vulkan wants three together to begin at a multiple of 16.
    float unusedX;
    float unusedY;
    float unusedZ;
};

float3 sideIn(uint3 place)
{
    return flowMap.SampleLevel(flowSampler, (float3(place) + 0.5) / float3(cells + 1), 0).xyz;
}

[numthreads(4, 4, 4)]
void main(uint3 place : SV_DispatchThreadID)
{
    if (any(place >= cells))
        return;
    if (all(place == 0)) {
        fields.Store4(at, asuint(float4(0.5 * cell * (1.0 - float3(cells)), cell)));
        fields.Store4(at + 16, uint4(cells, 0));
    }
    const float3 here = sideIn(place);
    const float3 next = float3(sideIn(place + uint3(1, 0, 0)).x, sideIn(place + uint3(0, 1, 0)).y,
                               sideIn(place + uint3(0, 0, 1)).z);
    const uint3 half_ = f32tof16(0.5 * (here + next));
    fields.Store2(at + 32 + 8 * (place.x + cells.x * (place.y + cells.y * place.z)),
                  uint2(half_.x | half_.y << 16, half_.z));
}
