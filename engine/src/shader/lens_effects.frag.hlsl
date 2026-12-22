// What a lens and film leave on the finished picture: colours parting towards
// the edges, dark corners, grain. After FXAA, which would take the grain for
// edges. The source is premultiplied and the result straight.

#include "dither.hlsli"

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer LensBlock : register(b0, space3)
{
    float4 shape; // x: vignette, y: its softness, z: aberration, w: 1 = linear
    float4 grain; // x: amount, yz: grains across and down, w: seed
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

// How far apart the ends of the spectrum land in a corner at an aberration of
// 1, as a share of the picture.
static const float kSpread = 0.03;
static const int kSpectrum = 8;

uint hash(uint3 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16;
    v.x += v.y * v.z;
    return v.x;
}

float grainAt(int2 cell)
{
    uint h = hash(uint3(asuint(cell), asuint(grain.w)));
    // Two uniform numbers make a triangle: mostly small, now and then large.
    return (float(h & 0xffffu) - float(h >> 16)) / 65535.0;
}

float4 main(Input input) : SV_Target
{
    const float2 uv = input.uv;
    const float2 fromCentre = uv * 2.0 - 1.0;

    float4 color;
    if (shape.z > 0.0) {
        // Along the spectrum from red to blue, so that the fringe is a smear
        // of colour and not three pictures side by side.
        const float2 spread = fromCentre * dot(fromCentre, fromCentre) * 0.5 *
                              shape.z * kSpread;
        float3 sum = 0.0;
        float3 total = 0.0;
        float alpha = 0.0;
        [unroll]
        for (int i = 0; i < kSpectrum; ++i) {
            float t = i / float(kSpectrum - 1);
            float3 weight = saturate(float3(1.0 - 2.0 * t, 1.0 - abs(2.0 * t - 1.0),
                                            2.0 * t - 1.0));
            float4 seen = sourceMap.SampleLevel(sourceSmp, uv + spread * (0.5 - t), 0.0);
            sum += seen.rgb * weight;
            total += weight;
            alpha += seen.a / kSpectrum;
        }
        color = float4(sum / total, alpha);
    } else {
        color = sourceMap.SampleLevel(sourceSmp, uv, 0.0);
    }

    if (shape.x > 0.0) {
        // 0 in the middle, 1 in the corners, whatever the picture's shape.
        float outwards = length(fromCentre) / sqrt(2.0);
        float light = 1.0 - shape.x * smoothstep(1.0 - max(shape.y, 0.01), 1.0, outwards);
        // It takes light away; a signal is that much light encoded.
        color.rgb *= shape.w > 0.5 ? light : pow(light, 1.0 / 2.2);
    }

    if (grain.x > 0.0) {
        float2 at = uv * grain.yz - 0.5;
        int2 cell = int2(floor(at));
        float2 f = at - floor(at);
        float value = lerp(lerp(grainAt(cell), grainAt(cell + int2(1, 0)), f.x),
                           lerp(grainAt(cell + int2(0, 1)), grainAt(cell + int2(1, 1)), f.x), f.y);
        // Of the colour itself, so black stays black, and least where film is
        // most exposed.
        float luma = saturate(dot(color.rgb, float3(0.2126, 0.7152, 0.0722)));
        color.rgb = max(color.rgb * (1.0 + value * grain.x * (1.0 - 0.8 * sqrt(luma))), 0.0);
    }

    if (color.a > 0.0)
        color.rgb /= color.a;
    if (shape.w < 0.5)
        color.rgb = saturate(color.rgb + phDither8(input.position.xy));
    return color;
}
