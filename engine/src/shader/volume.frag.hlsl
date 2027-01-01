// Smoke in a box (PhVolumeSolver), gone through along the line of each pixel
// from where that enters the box, or from the eye, to where it leaves or meets
// something. Drawn on the box's far faces, which are there from inside too.

// With PH_MARK into a view's masks: at each point as deep as one of the places
// that hide what is behind them, each as often as it hides.

#ifdef PH_MARK
#include "mark_share.hlsli"
#include "volume_box.hlsli"
#include "volume_lumps.hlsli"
#define FLOW_TEXTURE t1
#define FLOW_SAMPLER s1
#else
#define FLOW_TEXTURE t4
#define FLOW_SAMPLER s4
#define PH_FOG_REG b2
#define PH_FOG_SPACE space3
// Of lighting.hlsli it takes what is all round alone: what comes from the
// lamps is in lightMap (volume_light.comp.hlsl). These stay unused, after all
// that is there.
#define PH_SHADOW_TEX_REG t6
#define PH_SHADOW_SMP_REG s6
#define PH_COOKIE_TEX_REG t7
#define PH_COOKIE_SMP_REG s7
#define PH_LIGHTS_REG t8
#include "environment.hlsli"
#include "lighting.hlsli"
#include "fog.hlsli"
#include "volume_box.hlsli"
#include "volume_lumps.hlsli"
#endif
#include "volume_gaps.hlsli"

// rgb: its colour times how much there is; a: that.
Texture3D smokeMap : register(t0, space2);
SamplerState smokeSmp : register(s0, space2);
#ifndef PH_MARK
// Metres along the view to what is behind, 0 for nothing (PhSceneDepth). Read
// through its sampler for Metal's sake, as occlusionMap is.
Texture2D sceneDepth : register(t1, space2);
SamplerState sceneDepthSmp : register(s1, space2);
Texture3D lightMap : register(t2, space2);
SamplerState lightSmp : register(s2, space2);
Texture2D irradianceMap : register(t3, space2);
SamplerState irradianceSmp : register(s3, space2);
Texture3D gapMap : register(t5, space2); // volume_gaps.hlsli
SamplerState gapSmp : register(s5, space2);
#include "light_all_round.hlsli"
#endif
// w: how warm the air is (PhVolumeSolver::flow).
Texture3D flowMap : register(FLOW_TEXTURE, space2);
SamplerState flowSmp : register(FLOW_SAMPLER, space2);

cbuffer VolumeBlock : register(b0, space3)
{
    float4x4 toBox; // the world to the box's frame, whose middle is 0
    float4 eye;     // xyz: where it is; w: 1 where the view has no perspective
    float4 ahead;   // xyz: the way the view looks; w: 1 with a sceneDepth
    float4 box;     // xyz: half its sides; w: a cell's
    // rgb: multiplies its colour; w: how much a metre of a density of 1 hides
    float4 look;
    // x: steps at most; y: 1 where it is lit, 2 by lamps too; of the masks,
    // z: which picture it is; w: which thing
    float4 march;
    // x: metres the box's edges are soft for; y: how deep the lumps bite;
    // z: how many are in a metre; w: how large they are
    float4 shape;
    float4 drift;   // xyz: how far the lumps have gone
    // x: how bright flames are; y: how warm the faintest is; z: 1 by how much
    // warmer the brightest is
    float4 flame;
    float4 flowPart; // xyz: of flowMap, what is its cells
    float4 glows[16]; // rgb: a flame's light, from the faintest to the brightest
    float4 clipDepth; // how deep a point of the world is: dot with (point, 1)
    float4 clipScale; // by this, likewise
    float4 gaps; // xyz: cells of smokeMap; w: of a block, 0 without a gapMap
};

struct Input
{
    float3 world : TEXCOORD0;
    float4 position : SV_Position;
};

float3 inTexture(float3 at) { return at / (2.0 * box.xyz) + 0.5; }

#ifndef PH_MARK
// Whether there is nothing to see in a block, and if so how far along the line
// that goes on.
bool isGap(int3 block, float3 start, float3 along, out float until)
{
    until = 0.0;
    const float2 most =
        gapMap.SampleLevel(gapSmp, gapAt(block, gapBlocks(gaps.xyz, gaps.w)), 0).xy;
    if (most.x * look.w >= kThinnest || (flame.x > 0.0 && most.y > flame.y))
        return false;
    const float3 side = (float3(block) + step(0.0, along)) * gaps.w / gaps.xyz;
    const float3 slope = float3(abs(along.x) < 1e-7 ? 1e-7 : along.x,
                                abs(along.y) < 1e-7 ? 1e-7 : along.y,
                                abs(along.z) < 1e-7 ? 1e-7 : along.z);
    const float3 away = ((side - 0.5) * 2.0 * box.xyz - start) / abs(slope) * sign(slope);
    until = min(away.x, min(away.y, away.z));
    return true;
}
#endif

float3 glowOf(float hot)
{
    const float at = hot * 15.0;
    const int below = min((int)at, 14);
    return lerp(glows[below].rgb, glows[below + 1].rgb, at - below);
}

#ifdef PH_MARK
float4 main(Input input, out float deep : SV_Depth) : SV_Target
#else
// Premultiplied, over what is there.
float4 main(Input input) : SV_Target
#endif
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
    const float2 inside = inBox(start, along, box.xyz);
    const float near = max(inside.x, 0.0);
    float far = inside.y;
#ifndef PH_MARK
    if (ahead.w > 0.5) {
        float2 whole; // of the texture, which may be larger than the view
        sceneDepth.GetDimensions(whole.x, whole.y);
        const float behind =
            sceneDepth.SampleLevel(sceneDepthSmp, (floor(input.position.xy) + 0.5) / whole, 0).r;
        if (behind > 0.0)
            far = min(far, behind / max(dot(way, ahead.xyz), 1e-4));
    }
#endif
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

#ifdef PH_MARK
    const float marked = phMarkedFrom(input.position.xy, pcg((uint)march.w), (uint)march.z);
#else
    const float3 allRound = march.y > 0.5 ? phFromAllRound() : (float3)1.0;
#endif
    float3 light = 0.0;
    float through = 1.0;
    float distances = 0.0;
    float weights = 0.0;
#ifndef PH_MARK
    int3 block = -1;
    bool isEmpty = false;
#endif
    for (int k = 0; k < (int)steps && through > 0.005; ++k) {
        const float away = near + (k + offset) * stride;
        const float3 at = start + along * away;
#ifndef PH_MARK
        if (gaps.w > 0.5) {
            const int3 now = int3(inTexture(at) * gaps.xyz / gaps.w);
            if (any(now != block)) {
                block = now;
                float until;
                isEmpty = isGap(block, start, along, until);
                // To the last step in it: those after are where they would be.
                if (isEmpty)
                    k = max(k, (int)min((until - near) / stride - offset, steps));
            }
            if (isEmpty)
                continue;
        }
#endif
        const float edge = byTheEdge(at, box.xyz, shape.x);
        const float4 smoke = smokeMap.SampleLevel(smokeSmp, inTexture(at), 0);
        float thick = smoke.a * look.w * edge;
        float hot = 0.0;
        if (flame.x > 0.0) {
            const float heat = flowMap.SampleLevel(flowSmp, inTexture(at) * flowPart.xyz, 0).w;
            hot = saturate((heat - flame.y) * flame.z);
        }
        if (thick < kThinnest && hot <= 0.0)
            continue;
        if (shape.y > 0.0) {
            const float bites = shape.y * lumps(at * shape.z, drift.xyz);
            thick = bittenSmoke(thick, bites, shape.w);
            hot = bitten(hot, bites);
        }
        const float metres = stride * metresOf;
        // What this step sends to the eye is as much as it hides.
        const float share = through * (1.0 - exp(-thick * metres));
        float weight = share;
#ifndef PH_MARK
        if (share > 0.0) {
            float3 shine = allRound;
            if (march.y > 1.5)
                shine += lightMap.SampleLevel(lightSmp, inTexture(at), 0).rgb;
            light += smoke.rgb / max(smoke.a, 1e-6) * look.rgb * shine * share;
        }
#endif
        if (hot > 0.0) {
            // It glows all along the step, of which the smoke hides the rest.
            const float seen = thick * metres > 1e-3 ? share / thick : through * metres;
            const float3 glow = glowOf(hot) * (flame.x * edge * seen);
            light += glow;
            weight += max(glow.r, max(glow.g, glow.b));
        }
        distances += away * weight;
        weights += weight;
        through -= share;
#ifdef PH_MARK
        // Light that covers nothing has as much of a point as it is bright.
        if (weights > marked) {
            const float4 world = float4(from + way * away, 1.0);
            deep = saturate(dot(clipDepth, world) / dot(clipScale, world));
            return (float4)1.0;
        }
#endif
    }
#ifdef PH_MARK
    deep = 1.0;
    discard;
    return (float4)0.0;
#else
    if (weights < 1e-4)
        discard;
    const float cover = 1.0 - through;
    // The air before it, as far as it is on the whole.
    const float3 middle = from + way * (distances / weights);
    const float hidden = phFogCoverOf(middle);
    return float4(light * (1.0 - hidden) + phFogLightOf(middle) * (hidden * cover), cover);
#endif
}
