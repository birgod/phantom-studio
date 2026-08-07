// FXAA: fast approximate anti-aliasing over the finished image.
//
// Runs after tone mapping, on display-encoded colour, because its luma
// heuristics are calibrated for perceptual brightness -- given linear HDR it
// would find edges in the wrong places and leave the dark ones aliased.
//
// This is the compact FXAA 3.x form: classify the pixel by the luma spread of
// its four diagonal neighbours, skip everything that is not an edge, and blur
// only along the edge direction.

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

float4 main(Input input) : SV_Target
{
    float2 rcpFrame = params.xy;
    float2 uv = input.uv;

    float4 center = sourceMap.Sample(sourceSmp, uv);
    float lumaM = fxaaLuma(center.rgb);
    float lumaNW = fxaaLuma(sourceMap.Sample(sourceSmp, uv + float2(-1.0, -1.0) * rcpFrame).rgb);
    float lumaNE = fxaaLuma(sourceMap.Sample(sourceSmp, uv + float2( 1.0, -1.0) * rcpFrame).rgb);
    float lumaSW = fxaaLuma(sourceMap.Sample(sourceSmp, uv + float2(-1.0,  1.0) * rcpFrame).rgb);
    float lumaSE = fxaaLuma(sourceMap.Sample(sourceSmp, uv + float2( 1.0,  1.0) * rcpFrame).rgb);

    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));

    // Flat enough to leave alone. Most of the frame takes this path, which is
    // what makes the filter cheap.
    float range = lumaMax - lumaMin;
    if (range < max(params.w, lumaMax * params.z))
        return center;

    // Edge direction, perpendicular to the luma gradient.
    float2 dir;
    dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
    dir.y = ((lumaNW + lumaSW) - (lumaNE + lumaSE));

    float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * 0.25 * FXAA_REDUCE_MUL,
                          FXAA_REDUCE_MIN);
    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = clamp(dir * rcpDirMin, -FXAA_SPAN_MAX, FXAA_SPAN_MAX) * rcpFrame;

    // Two taps inside the edge, then two wider ones. The wide pair is used
    // only when it stays inside the local luma range; outside it the filter has
    // reached past the edge and would smear an unrelated surface into it.
    float3 rgbA = 0.5 * (sourceMap.Sample(sourceSmp, uv + dir * (1.0 / 3.0 - 0.5)).rgb +
                         sourceMap.Sample(sourceSmp, uv + dir * (2.0 / 3.0 - 0.5)).rgb);
    float3 rgbB = rgbA * 0.5 +
                  0.25 * (sourceMap.Sample(sourceSmp, uv + dir * -0.5).rgb +
                          sourceMap.Sample(sourceSmp, uv + dir * 0.5).rgb);

    float lumaB = fxaaLuma(rgbB);
    float3 result = (lumaB < lumaMin || lumaB > lumaMax) ? rgbA : rgbB;
    return float4(result, center.a);
}
