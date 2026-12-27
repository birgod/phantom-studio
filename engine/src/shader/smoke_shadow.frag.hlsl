// How much smoke is in the way of a light, for each way it shines: what hides,
// added up as far as four places along it (phThroughSmoke in lighting.hlsli).
// Added to what other smoke there is.

#include "volume_box.hlsli"
#include "volume_lumps.hlsli"

// a: how much there is.
Texture3D smokeMap : register(t0, space2);
SamplerState smokeSmp : register(s0, space2);

// Must match PhSmokeShadows.cpp's SmokeShadowUniform.
cbuffer SmokeShadow : register(b0, space3)
{
    float4x4 toWorld; // from the light's clip space
    float4x4 toBox;   // the world to the box's frame, whose middle is 0
    float4 origin;    // xyz: the light's place; w: 1 where all of it goes one way
    float4 heading;   // xyz: that way
    float4 box;       // xyz: half its sides; w: a cell's
    float4 look;      // x: how much a metre of a density of 1 hides; y: steps at most
    // As VolumeBlock's in volume.frag.hlsl.
    float4 shape;
    float4 drift;
    float4 reach;     // x: metres to where the smoke begins, y: to its end
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    const float2 ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    const float4 far4 = mul(toWorld, float4(ndc, 0.5, 1.0));
    const float3 place = far4.xyz / far4.w;
    // Metres are from the light, or of the world along its way.
    float3 from = origin.xyz;
    float3 way = heading.xyz;
    if (origin.w > 0.5)
        from = place - way * dot(place, way);
    else
        way = normalize(place - from);

    const float3 start = mul(toBox, float4(from, 1.0)).xyz;
    const float3 along = mul((float3x3)toBox, way);
    float2 inside = inBox(start, along, box.xyz);
    if (origin.w < 0.5)
        inside.x = max(inside.x, 0.0);
    if (inside.y <= inside.x)
        discard;

    const float metresOf = length(along); // of the box's, for one of the world's
    const float steps =
        clamp(ceil((inside.y - inside.x) * metresOf / box.w), 1.0, look.y);
    const float stride = (inside.y - inside.x) / steps;
    const float4 ends = reach.x + (reach.y - reach.x) * float4(0.25, 0.5, 0.75, 1.0);
    float4 sum = 0.0;
    for (int k = 0; k < (int)steps; ++k) {
        const float before = inside.x + k * stride;
        const float3 at = start + along * (before + 0.5 * stride);
        float thick = smokeMap.SampleLevel(smokeSmp, at / (2.0 * box.xyz) + 0.5, 0).a *
                      look.x * byTheEdge(at, box.xyz, shape.x);
        if (thick < 1e-4)
            continue;
        if (shape.y > 0.0)
            thick = bittenSmoke(thick, shape.y * lumps(at * shape.z, drift.xyz), shape.w);
        // Of the step a place is in, what is before it.
        sum += thick * metresOf * clamp(ends - before, 0.0, stride);
    }
    // Black long before, and what is between two pixels is still to be had.
    return min(sum, 30.0);
}
