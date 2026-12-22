#ifndef PH_SHADER_GRAPH_LAYER_HLSLI
#define PH_SHADER_GRAPH_LAYER_HLSLI

// A graph of a 2D layer: its colours are as seen on screen (signal), whatever
// the pictures hold and the canvas takes, so that it looks the same on an SDR
// canvas and an HDR one. color2d.hlsli has the conversions.

#include "color2d.hlsli"

float phGraphAspect() { return max(phLayer.x, 1e-6) / max(phLayer.y, 1e-6); }

#include "shader_graph.hlsli"

// sprite.vert.hlsl's output: where in the picture the pixel is.
struct PhGraphInput
{
    float2 texCoord : TEXCOORD0;
};

// Where on the layer the pixel is.
struct PhGraphPoint
{
    float2 uv;       // 0 to 1 across it, from the top left
    float3 position; // the same in layer heights: a circle is one here
    float2 pictureUv;
};

PhGraphPoint phGraphPoint(PhGraphInput input)
{
    PhGraphPoint at;
    at.pictureUv = input.texCoord;
    // The layer may show a part of the picture, or show it mirrored.
    at.uv = (input.texCoord - phSource.xy) / phSource.zw;
    at.position =
        float3(at.uv.x * phGraphAspect(), at.uv.y, 0.0);
    return at;
}

float phGraphTime() { return phLayer.w; }

// ── Textures ─────────────────────────────────────────────────────────────────

// Straight, as every texture is but a canvas's.
float4 phGraphData(float4 sampled, int slot)
{
    if (((phTextures.z >> slot) & 1) && sampled.a > 0.0)
        sampled.rgb /= saturate(sampled.a);
    return sampled;
}

float4 phGraphColor(float4 sampled, int slot)
{
    sampled = phGraphData(sampled, slot);
    if ((phTextures.y >> slot) & 1)
        sampled.rgb = phEncode22(sampled.rgb);
    return sampled;
}

// ── The layer's picture ──────────────────────────────────────────────────────

// Where in it a point of the layer is. Past the layer's edge the edge goes on:
// what is beyond may be a part of the picture that is cropped away. Half a texel
// inside it, or a smooth sampler mixes in what is beyond, which in an image that
// repeats is its other side.
float2 phGraphPictureUv(Texture2D picture, float2 uv)
{
    float2 texels;
    picture.GetDimensions(texels.x, texels.y);
    float2 inside = min(0.5 / max(texels * abs(phSource.zw), 1.0), 0.5);
    return phSource.xy + clamp(uv, inside, 1.0 - inside) * phSource.zw;
}

// A texel of it. Of a layer without one, nothing.
float4 phGraphPicture(float4 sampled)
{
    if (phTextures.w == 0)
        return (float4)0.0;
    sampled = phStraight(sampled);
    return float4(phTexelToSignal(sampled.rgb), sampled.a);
}

// The picture around `uv`, as far as `radius` in the layer's own size, nearer
// places counting for more: along a sunflower's spiral, which has no direction
// to show in the blur.
float4 phGraphBlur(Texture2D picture, SamplerState samples, float2 uv,
                   float radius, int count)
{
    // The golden angle, cosine and sine.
    const float2x2 next = float2x2(-0.73736888, -0.67549029,
                                   0.67549029, -0.73736888);
    float2 reach = max(radius, 0.0) / max(phLayer.xy, 1e-6);
    float2 way = float2(1.0, 0.0);
    float4 sum = (float4)0.0;
    float total = 0.0;
    for (int i = 0; i < count; ++i)
    {
        float part = (i + 0.5) / count;
        float weight = exp(-2.0 * part);
        float2 place = uv + way * sqrt(part) * reach;
        float4 texel = phGraphPicture(
            picture.SampleLevel(samples, phGraphPictureUv(picture, place), 0.0));
        // What is see-through has no colour to give.
        sum += float4(texel.rgb * texel.a, texel.a) * weight;
        total += weight;
        way = mul(next, way);
    }
    return sum.a > 0.0 ? float4(sum.rgb / sum.a, sum.a / total) : (float4)0.0;
}

// ── What the graph comes to ──────────────────────────────────────────────────

// Tinted and faded as any layer is (sprite.frag.hlsl).
float4 phGraphLayer(float3 color, float opacity)
{
    float4 result = float4(phSignalToTarget(color), saturate(opacity)) *
                    phColorToTarget(phTint);
    if (result.a < 0.001) discard;
    return phBlendOutput(result);
}

#endif // PH_SHADER_GRAPH_LAYER_HLSLI
