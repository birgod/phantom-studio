// Smoke in a box (PhVolumeSolver), gone through along the line of each pixel
// from where that enters the box, or from the eye, to where it leaves or meets
// something. Drawn on the box's far faces, which are there from inside too.

#define PH_SHADOW_TEX_REG t2
#define PH_SHADOW_SMP_REG s2
#define PH_COOKIE_TEX_REG t3
#define PH_COOKIE_SMP_REG s3
#define PH_FOG_REG b2
#define PH_FOG_SPACE space3
#include "environment.hlsli"
#include "lighting.hlsli"
#include "fog.hlsli"

// rgb: its colour times how much there is; a: that.
Texture3D smokeMap : register(t0, space2);
SamplerState smokeSmp : register(s0, space2);
// Metres along the view to what is behind, 0 for nothing (PhSceneDepth). Read
// through its sampler for Metal's sake, as occlusionMap is.
Texture2D sceneDepth : register(t1, space2);
SamplerState sceneDepthSmp : register(s1, space2);
Texture2D irradianceMap : register(t4, space2);
SamplerState irradianceSmp : register(s4, space2);

cbuffer VolumeBlock : register(b0, space3)
{
    float4x4 toBox; // the world to the box's frame, whose middle is 0
    float4 eye;     // xyz: where it is; w: 1 where the view has no perspective
    float4 ahead;   // xyz: the way the view looks; w: 1 with a sceneDepth
    float4 box;     // xyz: half its sides; w: a cell's
    // rgb: multiplies its colour; w: how much a metre of a density of 1 hides
    float4 look;
    float4 march;   // x: steps at most; y: 1 where it is lit
};

struct Input
{
    float3 world : TEXCOORD0;
    float4 position : SV_Position;
};

// Towards a light: few, as what is far off matters little one by one.
static const int kShadeSteps = 6;

float4 smokeAt(float3 at)
{
    return smokeMap.SampleLevel(smokeSmp, at / (2.0 * box.xyz) + 0.5, 0);
}

// Where a line is in the box, from and to; not at all where that is backwards.
float2 inBox(float3 start, float3 along)
{
    const float3 slope = float3(abs(along.x) < 1e-7 ? 1e-7 : along.x,
                                abs(along.y) < 1e-7 ? 1e-7 : along.y,
                                abs(along.z) < 1e-7 ? 1e-7 : along.z);
    const float3 a = (-box.xyz - start) / slope;
    const float3 b = (box.xyz - start) / slope;
    const float3 near = min(a, b), far = max(a, b);
    return float2(max(near.x, max(near.y, near.z)), min(far.x, min(far.y, far.z)));
}

// Whether nothing of the scene is between; one tap, as the fog's shafts.
bool shines(int i, float3 world)
{
    if (lightShadowTile[i].w < 0.5)
        return true;
    PhDepthMapLookup lookup;
    if (phLooksAllRound(i))
        lookup = phPointShadowLookup(i, world);
    else
        lookup = phDepthMapProject(lightShadowViewProjection[i], world, lightShadowTile[i].xyz);
    return !lookup.inside ||
           lookup.depth - 0.0004 <= shadowAtlasMap.SampleLevel(shadowAtlasSmp, lookup.uv, 0).r;
}

// What is left of a light after the smoke between.
float comesThrough(int i, float3 world, float3 at, float3 toLight)
{
    const float3 along = mul((float3x3)toBox, toLight);
    float far = inBox(at, along).y;
    if ((int)lightDirectionKind[i].w != PH_LIGHT_DIRECTIONAL)
        far = min(far, length(lightPositionRange[i].xyz - world));
    if (far <= 0.0)
        return 1.0;
    const float stride = far / kShadeSteps;
    float thick = 0.0;
    for (int k = 0; k < kShadeSteps; ++k)
        thick += smokeAt(at + along * ((k + 0.5) * stride)).a;
    return exp(-thick * look.w * stride * length(along));
}

// The light from all round: alike everywhere, as smoke has no side.
float3 fromAllRound()
{
    if (!phHasEnvironment())
        return ambientColor.rgb;
    static const float3 kWays[6] = {float3(1, 0, 0), float3(-1, 0, 0), float3(0, 1, 0),
                                    float3(0, -1, 0), float3(0, 0, 1), float3(0, 0, -1)};
    float3 sum = 0.0;
    for (int i = 0; i < 6; ++i)
        sum += irradianceMap.SampleLevel(irradianceSmp, phEnvEquirectangularUv(kWays[i]), 0).rgb;
    return sum / 6.0 * environmentTint.rgb * environmentParams.x;
}

float3 fromLamps(float3 world, float3 at)
{
    float3 sum = 0.0;
    for (int i = 0; i < lightCount.x; ++i) {
        PhLightSample lamp;
        if (!phSampleLight(i, world, lamp) || !shines(i, world))
            continue;
        // As a white wall sends it back: light goes to and fro in smoke before
        // it leaves, and a single turn on its way would be far too dark.
        sum += lamp.radiance * (comesThrough(i, world, at, lamp.L) / 3.14159265);
    }
    return sum;
}

// Premultiplied, over what is there.
float4 main(Input input) : SV_Target
{
    float3 from = eye.xyz;
    float3 way = input.world - eye.xyz;
    if (eye.w > 0.5) {
        from = input.world - ahead.xyz * dot(way, ahead.xyz);
        way = ahead.xyz;
    } else {
        way = normalize(way);
    }
    // The same line in the box, still by metres of the world.
    const float3 start = mul(toBox, float4(from, 1.0)).xyz;
    const float3 along = mul((float3x3)toBox, way);
    const float2 inside = inBox(start, along);
    const float near = max(inside.x, 0.0);
    float far = inside.y;
    if (ahead.w > 0.5) {
        float2 whole; // of the texture, which may be larger than the view
        sceneDepth.GetDimensions(whole.x, whole.y);
        const float behind =
            sceneDepth.SampleLevel(sceneDepthSmp, (floor(input.position.xy) + 0.5) / whole, 0).r;
        if (behind > 0.0)
            far = min(far, behind / max(dot(way, ahead.xyz), 1e-4));
    }
    if (far <= near)
        discard;

    const float metresOf = length(along); // of the box's, for one of the world's
    const float steps = clamp(ceil((far - near) * metresOf / box.w), 1.0, march.x);
    const float stride = (far - near) / steps;
    // Elsewhere on each of sixteen pixels: a 4x4 ordered matrix.
    const uint2 pixel = (uint2)input.position.xy & 3;
    const uint2 low = pixel & 1, high = pixel >> 1;
    const uint order = ((low.x ^ low.y) << 3) | (low.y << 2) | ((high.x ^ high.y) << 1) | high.y;
    const float offset = (order + 0.5) / 16.0;

    const bool isLit = march.y > 0.5;
    const float3 allRound = isLit ? fromAllRound() : (float3)1.0;
    float3 light = 0.0;
    float through = 1.0;
    float distances = 0.0;
    for (int k = 0; k < (int)steps && through > 0.005; ++k) {
        const float away = near + (k + offset) * stride;
        const float3 at = start + along * away;
        const float4 smoke = smokeAt(at);
        const float thick = smoke.a * look.w;
        if (thick < 1e-4)
            continue;
        // What this step sends to the eye is as much as it hides.
        const float share = through * (1.0 - exp(-thick * stride * metresOf));
        float3 shine = allRound;
        if (isLit)
            shine += fromLamps(from + way * away, at);
        light += smoke.rgb / smoke.a * look.rgb * shine * share;
        distances += away * share;
        through -= share;
    }
    const float cover = 1.0 - through;
    if (cover < 1e-4)
        discard;
    // The air before it, as far as it is on the whole.
    const float hidden = phFogCoverOf(from + way * (distances / cover));
    return float4(light * (1.0 - hidden) + fogLight.rgb * (hidden * cover), cover);
}
