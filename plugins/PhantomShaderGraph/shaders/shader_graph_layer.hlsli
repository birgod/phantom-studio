#ifndef PH_SHADER_GRAPH_LAYER_HLSLI
#define PH_SHADER_GRAPH_LAYER_HLSLI

// A graph of a 2D layer: its colours are as seen on screen (signal), whatever
// the pictures hold and the canvas takes, so that it looks the same on an SDR
// canvas and an HDR one. color2d.hlsli has the conversions.

#include "color2d.hlsli"

float phGraphAspect() { return max(phLayer.x, 1e-6) / max(phLayer.y, 1e-6); }

float3 phGraphToSignal(float3 color) { return color; }
float3 phGraphFromSignal(float3 signal) { return signal; }

#include "shader_graph.hlsli"

// sprite.vert.hlsl's output: where in the picture the pixel is. A pass
// (PH_GRAPH_PASS, fullscreen.vert.hlsl) is drawn over the whole layer, and gets
// where on that it is.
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
    // The layer may show a part of the picture, or show it mirrored.
#ifdef PH_GRAPH_PASS
    at.uv = input.texCoord;
    at.pictureUv = phSource.xy + input.texCoord * phSource.zw;
#else
    at.pictureUv = input.texCoord;
    at.uv = (input.texCoord - phSource.xy) / phSource.zw;
#endif
    at.position =
        float3(at.uv.x * phGraphAspect(), at.uv.y, 0.0);
    return at;
}

float phGraphTime() { return phLayer.w; }
// Seconds since the frame before.
float phGraphFrameTime() { return phLayer.z; }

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
    if ((phTextures.w & 1) == 0)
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

// ── What passes drew ─────────────────────────────────────────────────────────

// A pass holds its colours premultiplied, or what is see-through would show in a
// blur; the graph has them straight.
float4 phGraphStore(float4 color)
{
    float alpha = saturate(color.a);
    return float4(color.rgb * alpha, alpha);
}
float4 phGraphTake(float4 stored)
{
    return stored.a > 0.0 ? float4(stored.rgb / stored.a, stored.a)
                          : (float4)0.0;
}

float4 phGraphSample(Texture2D picture, SamplerState samples, float2 uv)
{
    return picture.Sample(samples, uv);
}

// What is read a frame later (PhShaderGraphPass::kept): within what it is
// stored in, and nothing where it is no number. By its bits: a compiler may
// take it that there are none such.
float4 phGraphKeep(float4 drawn, float most)
{
    uint4 bits = asuint(drawn) & 0x7fffffff;
    drawn = float4(bits.x > 0x7f800000 ? 0.0 : drawn.x,
                   bits.y > 0x7f800000 ? 0.0 : drawn.y,
                   bits.z > 0x7f800000 ? 0.0 : drawn.z,
                   bits.w > 0x7f800000 ? 0.0 : drawn.w);
    return clamp(drawn, -most, most);
}

// ── Pictures for code written by hand ────────────────────────────────────────

static const int kPhPictureOfLayer = 0; // the one the layer shows
static const int kPhPictureOfColor = 1; // what a pass drew
static const int kPhPictureOfData = 2;  // the same, four numbers as they are

// What an argument of a Shader Code node is.
struct Picture
{
    Texture2D texels;
    SamplerState samples;
    int kind;

    // Colour as seen on screen, and alpha; or the four numbers of one of Data.
    float4 Sample(float2 uv)
    {
        return Taken(texels.Sample(samples, Place(uv)));
    }
    float4 SampleLevel(float2 uv, float level)
    {
        return Taken(texels.SampleLevel(samples, Place(uv), level));
    }
    // Of one pixel, from the top left, mixed with no other. Past the edge, the
    // one at the edge.
    float4 Load(int2 pixel)
    {
        float2 size = Size();
        return SampleLevel((clamp((float2)pixel, 0.0, size - 1.0) + 0.5) / size,
                           0.0);
    }
    // In pixels: of what the layer shows of it.
    float2 Size()
    {
        float2 size;
        texels.GetDimensions(size.x, size.y);
        if (kind == kPhPictureOfLayer)
            size = max(round(size * abs(phSource.zw)), 1.0);
        return size;
    }

    float2 Place(float2 uv)
    {
        return kind == kPhPictureOfLayer ? phGraphPictureUv(texels, uv) : uv;
    }
    float4 Taken(float4 sampled)
    {
        if (kind == kPhPictureOfLayer)
            return phGraphPicture(sampled);
        return kind == kPhPictureOfColor ? phGraphTake(sampled) : sampled;
    }
};

// One way of a Gaussian blur, across or down: `radius`, in the layer's own size,
// is two standard deviations, as phGraphBlur's is. What is wide is read from a
// smaller level of the picture, in steps that much wider, so that any radius
// takes about as many reads. Works on what is stored, and gives that.
float4 phGraphGaussian(Texture2D picture, SamplerState samples, float2 uv,
                       float radius, float2 way)
{
    float2 texels;
    picture.GetDimensions(texels.x, texels.y);
    float deviation = dot(0.5 * max(radius, 0.0) / max(phLayer.xy, 1e-6),
                          way * texels);
    // A texel of the level is half a deviation, but no finer than the pixels
    // that are drawn.
    float pixel = max(dot(abs(ddx(uv)) + abs(ddy(uv)), way * texels), 1.0);
    float level = log2(max(deviation * 0.5, pixel));
    // ⚠️ Between two levels, the finer one's texels: in steps wider than those
    // some of them count for more than others, which shows as stripes.
    float stride = exp2(floor(level));
    // What the level is blurred already, by being smaller and smooth.
    float texel = exp2(level);
    float variance = deviation * deviation - (texel * texel - 1.0) * 0.25;
    deviation = sqrt(max(variance, 1e-6));

    int count = (int)min(ceil(3.0 * deviation / stride), 12.0);
    float falls = -0.5 * pow(stride / deviation, 2.0);
    float2 next = way * stride / texels;
    float4 sum = picture.SampleLevel(samples, uv, level);
    float total = 1.0;
    for (int i = 1; i <= count; ++i)
    {
        float weight = exp(falls * i * i);
        sum += (picture.SampleLevel(samples, uv + next * i, level) +
                picture.SampleLevel(samples, uv - next * i, level)) * weight;
        total += 2.0 * weight;
    }
    return sum / total;
}

// ── Bending and finding edges ────────────────────────────────────────────────

// Where to read for what is there to come from `way` of `amount`, in the layer's
// own size, to the left and below.
float2 phGraphDisplace(float2 uv, float2 way, float amount)
{
    return uv - way * float2(amount, -amount) / max(phLayer.xy, 1e-6);
}

// What is see-through is as dark as nothing at all, and an edge all the same.
float4 phGraphPresence(Picture picture, float2 uv)
{
    float4 texel = picture.SampleLevel(uv, 0.0);
    if (picture.kind != kPhPictureOfData)
        texel.rgb *= texel.a;
    return texel;
}

// Sobel's: how steep the picture is, across and down, in whichever of its
// numbers is the steepest. 1 where one goes from 0 to 1 at once.
float phGraphEdge(Picture picture, float2 uv, float reach)
{
    float2 next = max(reach, 0.0) / max(phLayer.xy, 1e-6);
    float4 at[9];
    for (int i = 0; i < 9; ++i)
        at[i] = phGraphPresence(
            picture, uv + next * float2(i % 3 - 1, i / 3 - 1));
    float4 across = at[2] + 2.0 * at[5] + at[8] - at[0] - 2.0 * at[3] - at[6];
    float4 down = at[6] + 2.0 * at[7] + at[8] - at[0] - 2.0 * at[1] - at[2];
    float4 steep = sqrt(across * across + down * down) * 0.25;
    return max(max(steep.x, steep.y), max(steep.z, steep.w));
}

// ── What the graph comes to ──────────────────────────────────────────────────

// Tinted and faded as any layer is (sprite.frag.hlsl).
float4 phGraphLayer(float3 color, float opacity)
{
    // A picture of light on an SDR canvas is toned down, whether this shader
    // read it or a pass did.
    float3 shown = (phTextures.w & 2) && !phTargetLinear()
                       ? phEncode22(toneMapToSdr(phDecode22(color)))
                       : phSignalToTarget(color);
    float4 result =
        float4(shown, saturate(opacity)) * phColorToTarget(phTint);
    if (result.a < 0.001) discard;
    return phBlendOutput(result);
}

#endif // PH_SHADER_GRAPH_LAYER_HLSLI
