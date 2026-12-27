// Light the air sends to the eye from the lamps that shine through it, with
// the shadows of what stands in their way: PH_SHAFTS_MARCH goes along each
// line at half the picture's size, each pixel of four by four at other places
// of it; PH_SHAFTS_SMOOTH puts those sixteen together; else the result is
// added to the picture. Neither of the last two reaches over an edge in depth.

#define PH_FOG_SPACE space3
#ifdef PH_SHAFTS_MARCH
#define PH_FOG_REG b2
#define PH_SHADOW_TEX_REG t1
#define PH_SHADOW_SMP_REG s1
#define PH_COOKIE_TEX_REG t2
#define PH_COOKIE_SMP_REG s2
#define PH_LIGHTS_REG t3
#include "environment.hlsli"
#include "lighting.hlsli"
#else
#define PH_FOG_REG b1
#endif
#include "fog.hlsli"
#include "fog_rays.hlsli"

Texture2D sceneDepth : register(t0, space2);
SamplerState sceneDepthSampler : register(s0, space2);
#ifndef PH_SHAFTS_MARCH
// rgb: light; a: how far along the view it was gathered up to.
Texture2D shafts : register(t1, space2);
SamplerState shaftsSampler : register(s1, space2);
#endif

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

// A half holds it.
static const float kNothing = 60000.0;

// Of the view, at a pixel of its own.
float metresAt(float2 pixel)
{
    const float metres = sceneDepth.Load(int3(rayView.xy + min(pixel, rayView.zw - 1.0), 0)).r;
    return metres > 0.0 ? min(metres, kNothing) : kNothing;
}

#ifdef PH_SHAFTS_MARCH
static const int kSteps = 16;

// One tap: the smoothing blurs its edge.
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

// How much of light that travels goes on `cosine` off its way (Henyey and
// Greenstein 1941), 1 for evenly round.
float onward(float cosine)
{
    const float g = rayFog.z;
    return (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * cosine, 1e-4), 1.5);
}

float4 main(Input input) : SV_Target
{
    const float2 pixel = floor(input.position.xy) * 2.0;
    const float metres = metresAt(pixel);
    const Ray ray = rayAt(rayView.xy + pixel + 1.0);
    const float end = min(metres * ray.metresAhead, rayFog.w);

    // Each of the sixteen once: a 4x4 ordered matrix.
    const uint2 cell = (uint2)input.position.xy & 3;
    const uint2 low = cell & 1, high = cell >> 1;
    const uint order = ((low.x ^ low.y) << 3) | (low.y << 2) | ((high.x ^ high.y) << 1) | high.y;
    const float offset = (order + 0.5) / 16.0;

    float3 light = 0;
    PhLightWalk walk = phAllLights();
    int i;
    while (phNextLight(walk, i)) {
        if (lightShadowTile(i).w < 0.5)
            continue;
        float from = fogShape.z, to = end;
        if ((int)lightDirectionKind(i).w != PH_LIGHT_DIRECTIONAL) {
            // No further than it reaches.
            const float3 away = lightPositionRange(i).xyz - ray.from;
            const float nearest = dot(away, ray.way);
            const float furthest = phAllRoundReach(i);
            const float reach = furthest * furthest - (dot(away, away) - nearest * nearest);
            if (reach <= 0.0)
                continue;
            from = max(from, nearest - sqrt(reach));
            to = min(to, nearest + sqrt(reach));
        }
        if (to <= from)
            continue;
        const float stride = (to - from) / kSteps;
        for (int k = 0; k < kSteps; ++k) {
            const float far = from + (k + offset) * stride;
            const float3 at = ray.from + ray.way * far;
            PhLightSample lamp;
            if (!phSampleLight(i, at, lamp) || !shines(i, at))
                continue;
            light += lamp.radiance * (onward(dot(lamp.L, ray.way)) * phFogAt(at.y - fogShape.x)
                                      * (1.0 - phFogCover(ray.from, ray.way, far))
                                      * (phThroughSmoke(i, at) * stride));
        }
    }
    return float4(min(light * fogLight.w * rayFog.y, kNothing), metres);
}
#else

float likeness(float a, float b)
{
    return 1.0 / (0.02 + abs(a - b) / max(min(a, b), 0.1));
}

float4 main(Input input) : SV_Target
{
    const int2 last = (int2)ceil(rayView.zw * 0.5) - 1;
#ifdef PH_SHAFTS_SMOOTH
    const int2 self = (int2)input.position.xy;
    const float metres = shafts.Load(int3(self, 0)).a;
    float4 sum = 0;
    for (int y = -2; y < 2; ++y)
        for (int x = -2; x < 2; ++x) {
            const float4 tap = shafts.Load(int3(clamp(self + int2(x, y), 0, last), 0));
            sum += float4(tap.rgb, 1.0) * likeness(metres, tap.a);
        }
    return float4(sum.rgb / sum.a, metres);
#else
    const float2 pixel = input.position.xy - rayView.xy;
    const float metres = metresAt(floor(pixel));
    const float2 at = pixel * 0.5 - 0.5;
    const int2 base = (int2)floor(at);
    const float2 part = at - base;
    float4 sum = 0;
    for (int i = 0; i < 4; ++i) {
        const int2 corner = int2(i & 1, i >> 1);
        const float4 tap = shafts.Load(int3(clamp(base + corner, 0, last), 0));
        const float2 share = abs(1.0 - corner - part);
        sum += float4(tap.rgb, 1.0) * (share.x * share.y + 1e-3) * likeness(metres, tap.a);
    }
    const float3 light = sum.rgb / sum.a;
    // Over a transparent background it covers as much as it is bright: the
    // tone curve divides by the alpha.
    return float4(light, saturate(max(light.r, max(light.g, light.b))));
#endif
}
#endif
