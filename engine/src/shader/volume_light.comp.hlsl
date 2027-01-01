// What of the scene's lamps gets to each part of a volume, once: every pixel
// then looks it up, rather than look from each of its steps towards each lamp.

#define PH_LIGHT_REG b1
#define PH_LIGHT_SPACE space2
#define PH_LIGHT_MAP_SPACE space0
#define PH_SHADOW_TEX_REG t1
#define PH_SHADOW_SMP_REG s1
#define PH_COOKIE_TEX_REG t2
#define PH_COOKIE_SMP_REG s2
#define PH_LIGHTS_REG t8
#include "environment.hlsli"
#include "lighting.hlsli"
#include "volume_box.hlsli"
#include "volume_gaps.hlsli"

Texture3D smokeMap : register(t0, space0);
SamplerState smokeSmp : register(s0, space0);
// Of the other smoke near by.
Texture3D firstMap : register(t3, space0);
SamplerState firstSmp : register(s3, space0);
Texture3D secondMap : register(t4, space0);
SamplerState secondSmp : register(s4, space0);
Texture3D thirdMap : register(t5, space0);
SamplerState thirdSmp : register(s5, space0);
Texture3D fourthMap : register(t6, space0);
SamplerState fourthSmp : register(s6, space0);
Texture3D gapMap : register(t7, space0); // volume_gaps.hlsli
SamplerState gapSmp : register(s7, space0);
[[vk::image_format("rgba16f")]]
RWTexture3D<float4> reached : register(u0, space1);

struct Other
{
    float4x4 toBox;
    float4 box;      // as the volume's
    float4 look;     // x: how much a metre of a density of 1 hides
    uint4 lights[2]; // that it is in the way of, a bit each
};

// Must match PhVolumeDraw.cpp's LightUniform.
cbuffer Volume : register(b0, space2)
{
    float4x4 toWorld; // from the box's frame, whose middle is 0
    float4x4 toBox;
    float4 box;  // xyz: half its sides; w: metres its edges are soft for
    float4 look; // x: how much a metre of a density of 1 hides; y: scattering;
                 // z: how many others there are; w: cells of a block of gapMap,
                 // 0 without one
    Other others[4];
};

// Towards a light: few, as what is far off matters little one by one.
static const int kShadeSteps = 8;
// All the way through another.
static const int kOtherSteps = 12;

// How much of a cell it shines on: by four corners of it, none beside another.
float shinesOn(int i, float3 at, float3 cell)
{
    if (lightShadowTile(i).w < 0.5)
        return 1.0;
    float sum = 0.0;
    for (int k = 0; k < 4; ++k) {
        const float3 side = float3((k & 1) ? 0.25 : -0.25, (k & 2) ? 0.25 : -0.25,
                                   (k == 1 || k == 2) ? 0.25 : -0.25);
        sum += phShines(i, mul(toWorld, float4(at + side * cell, 1.0)).xyz) ? 0.25 : 0.0;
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

float smokeOf(int which, float3 uv)
{
    if (which == 0)
        return firstMap.SampleLevel(firstSmp, uv, 0).a;
    if (which == 1)
        return secondMap.SampleLevel(secondSmp, uv, 0).a;
    if (which == 2)
        return thirdMap.SampleLevel(thirdSmp, uv, 0).a;
    return fourthMap.SampleLevel(fourthSmp, uv, 0).a;
}

// And after the other smoke.
float pastOthers(int i, float3 world, float3 toLight)
{
    const float far = (int)lightDirectionKind(i).w == PH_LIGHT_DIRECTIONAL
                          ? 1e30
                          : length(lightPositionRange(i).xyz - world);
    float thick = 0.0;
    for (int which = 0; which < (int)look.z; ++which) {
        const Other other = others[which];
        if (((other.lights[i / 128][(i / 32) % 4] >> (i % 32)) & 1) == 0)
            continue;
        const float3 at = mul(other.toBox, float4(world, 1.0)).xyz;
        const float3 along = mul((float3x3)other.toBox, toLight);
        const float2 inside = inBox(at, along, other.box.xyz);
        const float start = max(inside.x, 0.0);
        const float stride = (min(inside.y, far) - start) / kOtherSteps;
        if (stride <= 0.0)
            continue;
        float sum = 0.0;
        for (int k = 0; k < kOtherSteps; ++k) {
            const float3 there = at + along * (start + (k + 0.5) * stride);
            sum += smokeOf(which, there / (2.0 * other.box.xyz) + 0.5) *
                   byTheEdge(there, other.box.xyz, other.box.w);
        }
        thick += sum * other.look.x * stride * length(along);
    }
    return exp(-thick);
}

// Whether a cell, or one beside it, is where there is smoke to shine on.
bool isNeeded(float3 cell, float3 cells)
{
    if (look.w < 0.5)
        return true;
    float3 smokeCells;
    smokeMap.GetDimensions(smokeCells.x, smokeCells.y, smokeCells.z);
    const float3 blocks = gapBlocks(smokeCells, look.w);
    const float3 each = smokeCells / cells / look.w;
    const int3 first = max(int3(floor((cell - 1.0) * each)), 0);
    const int3 last = min(int3(floor((cell + 2.0) * each)), int3(blocks) - 1);
    int3 at;
    for (at.z = first.z; at.z <= last.z; ++at.z)
        for (at.y = first.y; at.y <= last.y; ++at.y)
            for (at.x = first.x; at.x <= last.x; ++at.x)
                if (gapMap.SampleLevel(gapSmp, gapAt(at, blocks), 0).x * look.x >= kThinnest)
                    return true;
    return false;
}

[numthreads(4, 4, 4)]
void main(uint3 cell : SV_DispatchThreadID)
{
    uint3 cells;
    reached.GetDimensions(cells.x, cells.y, cells.z);
    if (any(cell >= cells))
        return;
    if (!isNeeded(float3(cell), float3(cells))) {
        reached[cell] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }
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
        sum += lamp.radiance * (open * comesThrough(i, world, at, lamp.L) *
                                pastOthers(i, world, lamp.L) *
                                phThroughParticles(i, world, 0.0) / 3.14159265);
    }
    // As much as a half holds.
    reached[cell] = float4(min(sum, 60000.0), 1.0);
}
