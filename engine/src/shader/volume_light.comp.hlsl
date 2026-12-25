// What of the scene's lamps gets to each part of a volume, once: every pixel
// then looks it up, rather than look from each of its steps towards each lamp.

#define PH_LIGHT_REG b1
#define PH_LIGHT_SPACE space2
#define PH_LIGHT_MAP_SPACE space0
#define PH_SHADOW_TEX_REG t1
#define PH_SHADOW_SMP_REG s1
#define PH_COOKIE_TEX_REG t2
#define PH_COOKIE_SMP_REG s2
#define PH_LIGHTS_REG t3
#include "environment.hlsli"
#include "lighting.hlsli"
#include "volume_box.hlsli"

Texture3D smokeMap : register(t0, space0);
SamplerState smokeSmp : register(s0, space0);
[[vk::image_format("rgba16f")]]
RWTexture3D<float4> reached : register(u0, space1);

// Must match PhVolumeDraw.cpp's LightUniform.
cbuffer Volume : register(b0, space2)
{
    float4x4 toWorld; // from the box's frame, whose middle is 0
    float4x4 toBox;
    float4 box;  // xyz: half its sides; w: metres its edges are soft for
    float4 look; // x: how much a metre of a density of 1 hides; y: scattering
};

// Towards a light: few, as what is far off matters little one by one.
static const int kShadeSteps = 8;

// Whether nothing of the scene is between; one tap, as the fog's shafts.
bool shines(int i, float3 world)
{
    PhDepthMapLookup lookup;
    if (phLooksAllRound(i))
        lookup = phPointShadowLookup(i, world);
    else
        lookup = phDepthMapProject(lightShadowViewProjection(i), world, lightShadowTile(i).xyz);
    return !lookup.inside ||
           lookup.depth - 0.0004 <= shadowAtlasMap.SampleLevel(shadowAtlasSmp, lookup.uv, 0).r;
}

// How much of a cell it shines on: by four corners of it, none beside another.
float shinesOn(int i, float3 at, float3 cell)
{
    if (lightShadowTile(i).w < 0.5)
        return 1.0;
    float sum = 0.0;
    for (int k = 0; k < 4; ++k) {
        const float3 side = float3((k & 1) ? 0.25 : -0.25, (k & 2) ? 0.25 : -0.25,
                                   (k == 1 || k == 2) ? 0.25 : -0.25);
        sum += shines(i, mul(toWorld, float4(at + side * cell, 1.0)).xyz) ? 0.25 : 0.0;
    }
    return sum;
}

// What is left of a light after the smoke between.
float comesThrough(int i, float3 world, float3 at, float3 toLight)
{
    const float3 along = mul((float3x3)toBox, toLight);
    float far = inBox(at, along, box.xyz).y;
    if ((int)lightDirectionKind(i).w != PH_LIGHT_DIRECTIONAL)
        far = min(far, length(lightPositionRange(i).xyz - world));
    if (far <= 0.0)
        return 1.0;
    const float stride = far / kShadeSteps;
    float thick = 0.0;
    for (int k = 0; k < kShadeSteps; ++k) {
        const float3 there = at + along * ((k + 0.5) * stride);
        thick += smokeMap.SampleLevel(smokeSmp, there / (2.0 * box.xyz) + 0.5, 0).a *
                 byTheEdge(there, box.xyz, box.w);
    }
    thick *= look.x * stride * length(along);
    // Light that is turned aside on its way mostly goes on: part of it gets
    // much further than what comes straight (Wrenninge et al. 2013).
    return lerp(exp(-thick), exp(-0.25 * thick), 0.5 * look.y);
}

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    uint3 cells;
    reached.GetDimensions(cells.x, cells.y, cells.z);
    if (any(cell >= cells))
        return;
    const float3 size = 2.0 * box.xyz / cells;
    const float3 at = (cell + 0.5) * size - box.xyz;
    const float3 world = mul(toWorld, float4(at, 1.0)).xyz;
    float3 sum = 0.0;
    PhLightWalk walk = phAllLights();
    int i;
    while (phNextLight(walk, i)) {
        PhLightSample lamp;
        if (!phSampleLight(i, world, lamp))
            continue;
        const float open = shinesOn(i, at, size);
        if (open <= 0.0)
            continue;
        // As a white wall sends it back: light goes to and fro in smoke before
        // it leaves, and a single turn on its way would be far too dark.
        sum += lamp.radiance * (open * comesThrough(i, world, at, lamp.L) / 3.14159265);
    }
    // As much as a half holds.
    reached[cell] = float4(min(sum, 60000.0), 1.0);
}
