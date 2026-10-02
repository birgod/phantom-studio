// FXAA: fast approximate anti-aliasing over the finished image.
//
// Runs after tone mapping, on display-encoded colour, because its luma
// heuristics are calibrated for perceptual brightness -- given linear HDR it
// would find edges in the wrong places and leave the dark ones aliased.
//
// This is the compact FXAA 3.x form: classify the pixel by the luma spread of
// its four diagonal neighbours, skip everything that is not an edge, and blur
// only along the edge direction.
//
// ⚠️ The image may have holes: a camera drawing into a texture over nothing
// leaves it transparent where it sees nothing. So the source is premultiplied
// (tone mapping writes it so for this pass), every tap is filtered as a whole
// RGBA, and the result goes out straight. Blurring only the colour against the
// transparent black beside an edge, and keeping the centre's alpha, left the
// edge opaque and darkened -- a black rim on everything shown over something.
// The edge is also found by its alpha: a dark surface against nothing has no
// luma step to find.

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer FxaaBlock : register(b0, space3)
{
    float4 params; // xy=1/resolution, z=edge threshold, w=minimum threshold
};

static const float FXAA_SPAN_MAX = 8.0;
static const float FXAA_REDUCE_MUL = 1.0 / 8.0;
static const float FXAA_REDUCE_MIN = 1.0 / 128.0;

struct Input
{
    float2 uv : TEXCOORD0;
};

float fxaaLuma(float3 rgb)
{
    return dot(rgb, float3(0.299, 0.587, 0.114));
}

// What the edge search compares. Alpha is a constant on an opaque image, so it
// cancels from every difference taken of it and the filter is FXAA as is.
float fxaaKey(float4 rgba)
{
    return fxaaLuma(rgba.rgb) + rgba.a;
}

float4 straight(float4 premultiplied)
{
    return premultiplied.a > 0.0
               ? float4(premultiplied.rgb / premultiplied.a, premultiplied.a)
               : premultiplied;
}

float4 main(Input input) : SV_Target
{
    float2 rcpFrame = params.xy;
    float2 uv = input.uv;

    float4 center = sourceMap.Sample(sourceSmp, uv);
    float4 nw = sourceMap.Sample(sourceSmp, uv + float2(-1.0, -1.0) * rcpFrame);
    float4 ne = sourceMap.Sample(sourceSmp, uv + float2( 1.0, -1.0) * rcpFrame);
    float4 sw = sourceMap.Sample(sourceSmp, uv + float2(-1.0,  1.0) * rcpFrame);
    float4 se = sourceMap.Sample(sourceSmp, uv + float2( 1.0,  1.0) * rcpFrame);

    float lumaM = fxaaLuma(center.rgb);
    float lumaNW = fxaaLuma(nw.rgb);
    float lumaNE = fxaaLuma(ne.rgb);
    float lumaSW = fxaaLuma(sw.rgb);
    float lumaSE = fxaaLuma(se.rgb);

    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    float alphaMin = min(center.a, min(min(nw.a, ne.a), min(sw.a, se.a)));
    float alphaMax = max(center.a, max(max(nw.a, ne.a), max(sw.a, se.a)));

    // Flat enough to leave alone. Most of the frame takes this path, which is
    // what makes the filter cheap.
    float range = lumaMax - lumaMin;
    float alphaRange = alphaMax - alphaMin;
    if (range < max(params.w, lumaMax * params.z) &&
        alphaRange < max(params.w, alphaMax * params.z))
        return straight(center);

    float keyM = fxaaKey(center);
    float keyNW = fxaaKey(nw);
    float keyNE = fxaaKey(ne);
    float keySW = fxaaKey(sw);
    float keySE = fxaaKey(se);
    float keyMin = min(keyM, min(min(keyNW, keyNE), min(keySW, keySE)));
    float keyMax = max(keyM, max(max(keyNW, keyNE), max(keySW, keySE)));

    // Edge direction, perpendicular to the gradient.
    float2 dir;
    dir.x = -((keyNW + keyNE) - (keySW + keySE));
    dir.y = ((keyNW + keySW) - (keyNE + keySE));

    float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * 0.25 * FXAA_REDUCE_MUL,
                          FXAA_REDUCE_MIN);
    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = clamp(dir * rcpDirMin, -FXAA_SPAN_MAX, FXAA_SPAN_MAX) * rcpFrame;

    // Two taps inside the edge, then two wider ones. The wide pair is used
    // only when it stays inside the local range; outside it the filter has
    // reached past the edge and would smear an unrelated surface into it.
    float4 rgbaA = 0.5 * (sourceMap.Sample(sourceSmp, uv + dir * (1.0 / 3.0 - 0.5)) +
                          sourceMap.Sample(sourceSmp, uv + dir * (2.0 / 3.0 - 0.5)));
    float4 rgbaB = rgbaA * 0.5 +
                   0.25 * (sourceMap.Sample(sourceSmp, uv + dir * -0.5) +
                           sourceMap.Sample(sourceSmp, uv + dir * 0.5));

    float keyB = fxaaKey(rgbaB);
    return straight((keyB < keyMin || keyB > keyMax) ? rgbaA : rgbaB);
}
