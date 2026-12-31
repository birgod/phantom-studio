// The steps of PhBloom, one shader each (see the variants in CMakeLists.txt):
//   PH_BLOOM_BRIGHT  the picture's bright parts, at half its size
//   PH_BLOOM_DOWN    a step into the next smaller one
//   PH_BLOOM_UP      a step into the next larger one, mixed over it by alpha
//   PH_BLOOM_WIDE    a step as a picture of its light alone, premultiplied and
//                    in the terms of what it goes over
// The filters are Jimenez's (Advances in Real-Time Rendering, 2014): thirteen
// taps down and nine up. Fewer let a small bright thing flicker as it moves.

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer BloomBlock : register(b0, space3)
{
    float4 texel;  // xy: one source texel in uv, z: exposure, w: 1 = signal in
    float4 params; // x: threshold, y: knee, z: how much of the step below
    float4 part;   // PH_BLOOM_BRIGHT: from the uv of the whole picture to that of
                   // the part of it the source holds: xy times it, and zw more
                   // PH_BLOOM_WIDE: rgb: how much of the light, w: 1 = signal out
};

struct Input
{
    float2 uv : TEXCOORD0;
};

float3 tap(float2 uv, float x, float y)
{
    float3 color = sourceMap.SampleLevel(sourceSmp, uv + float2(x, y) * texel.xy, 0.0).rgb;
#ifdef PH_BLOOM_BRIGHT
    // One infinite or undefined pixel would spread over the whole picture.
    color = min(max(color, 0.0), 60000.0);
    if (texel.w > 0.5)
        color = pow(color, 2.2);
#endif
    return color;
}

float brightest(float3 color)
{
    return max(color.r, max(color.g, color.b));
}

#if defined(PH_BLOOM_BRIGHT) || defined(PH_BLOOM_DOWN)
float4 main(Input input) : SV_Target
{
#ifdef PH_BLOOM_BRIGHT
    const float2 uv = input.uv * part.xy + part.zw;
#else
    const float2 uv = input.uv;
#endif
    float3 a = tap(uv, -2, -2), b = tap(uv, 0, -2), c = tap(uv, 2, -2);
    float3 d = tap(uv, -1, -1), e = tap(uv, 1, -1);
    float3 f = tap(uv, -2, 0), g = tap(uv, 0, 0), h = tap(uv, 2, 0);
    float3 i = tap(uv, -1, 1), j = tap(uv, 1, 1);
    float3 k = tap(uv, -2, 2), l = tap(uv, 0, 2), m = tap(uv, 2, 2);

    // Five overlapping squares, the middle one worth half.
    float3 squares[5] = {(d + e + i + j) * 0.25, (a + b + f + g) * 0.25,
                         (b + c + g + h) * 0.25, (f + g + k + l) * 0.25,
                         (g + h + l + m) * 0.25};
    const float weights[5] = {0.5, 0.125, 0.125, 0.125, 0.125};
    float3 sum = 0.0;
#ifdef PH_BLOOM_BRIGHT
    // Each square counts for less the brighter it is, or a glint one pixel
    // large would light the picture up and vanish again as it moves.
    float total = 0.0;
    [unroll]
    for (int n = 0; n < 5; ++n) {
        float weight = weights[n] / (1.0 + brightest(squares[n]) * texel.z);
        sum += squares[n] * weight;
        total += weight;
    }
    sum /= total;

    // Nothing below threshold - knee, all that is above threshold + knee, a
    // parabola between the two.
    float level = brightest(sum) * texel.z;
    float soft = clamp(level - params.x + params.y, 0.0, 2.0 * params.y);
    soft = soft * soft / (4.0 * params.y + 1e-4);
    sum *= max(soft, level - params.x) / max(level, 1e-4);
#else
    [unroll]
    for (int n = 0; n < 5; ++n)
        sum += squares[n] * weights[n];
#endif
    return float4(sum, 1.0);
}
#else
float4 main(Input input) : SV_Target
{
    const float2 uv = input.uv;
    float3 sum = tap(uv, 0, 0) * 4.0;
    sum += (tap(uv, -1, 0) + tap(uv, 1, 0) + tap(uv, 0, -1) + tap(uv, 0, 1)) * 2.0;
    sum += tap(uv, -1, -1) + tap(uv, 1, -1) + tap(uv, -1, 1) + tap(uv, 1, 1);
#ifdef PH_BLOOM_WIDE
    // As phLightOver has it over nothing.
    float3 light = sum / 16.0 * part.rgb;
    if (part.w > 0.5)
        light = pow(saturate(light), 1.0 / 2.2);
    return float4(light, saturate(brightest(light)));
#else
    return float4(sum / 16.0, params.z);
#endif
}
#endif
