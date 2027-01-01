// Copies of a mesh that bend, each by itself (PhCopyPoses): bound after where
// they are, and not read where they do not.

#ifndef PH_POSES_REG
#define PH_POSES_REG t2
#endif
ByteAddressBuffer poses : register(PH_POSES_REG, space0);

// A vertex as the joints of a copy have it. `posing` is how many of those there
// are, 0 where none bend, and where in the buffer the first copy's begin. What
// is before those says how the vertices follow: 16 bytes each, four joints and
// four weights, 1 in all.
// ⚠️ By the vertex's number, which on Direct3D does not count a mesh part's
// first vertex.
void phPose(ByteAddressBuffer from, uint2 posing, uint copy, uint vertex,
            inout float3 position, inout float3 normal)
{
    if (posing.x == 0)
        return;
    const uint4 packed = from.Load4(vertex * 16);
    const uint4 joints = uint4(packed.x & 0xffff, packed.x >> 16, packed.y & 0xffff, packed.y >> 16);
    const float4 weights = float4(packed.z & 0xffff, packed.z >> 16,
                                  packed.w & 0xffff, packed.w >> 16) / 65535.0;
    float4 x = 0.0, y = 0.0, z = 0.0;
    for (uint i = 0; i < 4; ++i) {
        if (weights[i] == 0.0)
            continue;
        const uint at = posing.y + (copy * posing.x + joints[i]) * 48;
        x += weights[i] * asfloat(from.Load4(at));
        y += weights[i] * asfloat(from.Load4(at + 16));
        z += weights[i] * asfloat(from.Load4(at + 32));
    }
    const float4 was = float4(position, 1.0);
    position = float3(dot(x, was), dot(y, was), dot(z, was));
    normal = float3(dot(x.xyz, normal), dot(y.xyz, normal), dot(z.xyz, normal));
}
