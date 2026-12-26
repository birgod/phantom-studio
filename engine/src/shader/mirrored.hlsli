#ifndef PH_MIRRORED_HLSLI
#define PH_MIRRORED_HLSLI

// What a surface is to a ray that it mirrors (PhScreenReflections): which way
// it faces and how rough it is, drawn in place of its colour. The third is
// below 0, as no colour is: what does not mirror draws that.

float2 phFolded(float2 at)
{
    return (1.0 - abs(at.yx)) * float2(at.x >= 0.0 ? 1.0 : -1.0, at.y >= 0.0 ? 1.0 : -1.0);
}

float3 phSeenOf(float3 normal, float roughness)
{
    normal /= abs(normal.x) + abs(normal.y) + abs(normal.z);
    return float3(normal.z >= 0.0 ? normal.xy : phFolded(normal.xy), -1.0 - saturate(roughness));
}

bool phIsSeen(float4 seen) { return seen.z < 0.0; }
float phSeenRoughness(float4 seen) { return -1.0 - seen.z; }
float3 phSeenNormal(float4 seen)
{
    float3 normal = float3(seen.xy, 1.0 - abs(seen.x) - abs(seen.y));
    if (normal.z < 0.0)
        normal.xy = phFolded(normal.xy);
    return normalize(normal);
}

#endif // PH_MIRRORED_HLSLI
