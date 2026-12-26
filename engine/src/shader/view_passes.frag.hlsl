// What a view holds besides its colours (PhViewPasses): how far each point of
// it is, where it was a moment before, and which way it faces.
#include "mirrored.hlsli"
#include "motion_path.hlsli"

Texture2D seenMap : register(t0, space2);
SamplerState seenSmp : register(s0, space2);
Texture2D metresMap : register(t1, space2);
SamplerState metresSmp : register(s1, space2);
Texture2D movedMap : register(t2, space2);
SamplerState movedSmp : register(s2, space2);

cbuffer Block : register(b0, space3)
{
    // phViewLines, by rows.
    float4 lineStart[3];
    float4 lineAlong[3];
    // phMotionPath.
    float4 pathStart[3];
    float4 pathAlong[3];
    int4 sizes; // xy: of the picture, z: 1 where the moment before is known,
                // w: 1 with something that moved by itself
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

struct Output
{
    float4 distances : SV_Target0; // x: metres, yz: pixels to where it was, up
                                   // being more, w: 1 where there is something
    float4 normal : SV_Target1;    // in the world
};

float2 placeOf(int2 pixel)
{
    return float2(2.0, -2.0) * (float2(pixel) + 0.5) / float2(sizes.xy) + float2(-1.0, 1.0);
}

float metresAt(int2 pixel) { return metresMap.Load(int3(pixel, 0)).r; }

// From the eye.
float3 pointAt(int2 pixel, float metres)
{
    const float3 at = float3(placeOf(pixel), 1.0);
    return float3(dot(lineStart[0].xyz, at), dot(lineStart[1].xyz, at), dot(lineStart[2].xyz, at)) +
           metres * float3(dot(lineAlong[0].xyz, at), dot(lineAlong[1].xyz, at), dot(lineAlong[2].xyz, at));
}

// From a point to the next one, on the side where the surface goes on.
float3 edgeOf(int2 pixel, int2 aside, float3 here, float metres)
{
    const int2 after = pixel + aside, before = pixel - aside;
    const float next = all(after < sizes.xy) ? metresAt(after) : 0.0;
    const float last = all(before >= 0) ? metresAt(before) : 0.0;
    const bool isAfter = next > 0.0 && (last <= 0.0 || abs(next - metres) <= abs(last - metres));
    if (isAfter)
        return pointAt(after, next) - here;
    return last > 0.0 ? here - pointAt(before, last) : (float3)0.0;
}

Output main(Input input)
{
    const int2 pixel = int2(input.position.xy);
    const float metres = metresAt(pixel);
    Output output;
    output.distances = output.normal = (float4)0.0;
    if (sizes.z != 0)
    {
        const float4 moved = sizes.w != 0 ? movedMap.Load(int3(pixel, 0)) : (float4)0.0;
        const float2 came = phCame(pathStart, pathAlong, placeOf(pixel), metres, moved);
        output.distances.yz = -0.5 * came * float2(sizes.xy);
    }
    if (metres <= 0.0)
        return output;
    output.distances.x = metres;
    output.distances.w = 1.0;

    const float4 seen = seenMap.Load(int3(pixel, 0));
    if (phIsSeen(seen))
    {
        output.normal = float4(phSeenNormal(seen), 1.0);
        return output;
    }
    // A material that says nothing of itself: the way its surface lies.
    const float3 here = pointAt(pixel, metres);
    float3 normal = cross(edgeOf(pixel, int2(1, 0), here, metres), edgeOf(pixel, int2(0, 1), here, metres));
    if (dot(normal, normal) <= 0.0)
        return output;
    const float3 at = float3(placeOf(pixel), 1.0);
    const float3 away = float3(dot(lineAlong[0].xyz, at), dot(lineAlong[1].xyz, at), dot(lineAlong[2].xyz, at));
    normal = normalize(normal);
    output.normal = float4(dot(normal, away) > 0.0 ? -normal : normal, 1.0);
    return output;
}
