// UYVY (YUV 4:2:2) -> RGB.
//
// The frame is uploaded as it arrives from a capture card: one RGBA8 texel a
// pair of pixels, holding Cb Y0 Cr Y1. A filter would blend the two pixels of
// a pair and the samples of different kinds, so each pixel reads its texel by
// hand. Chroma is sited with the pair's first pixel; the second, halfway
// between two samples, takes their average (the last pixel of a row repeats
// its pair's). The matrix, range and colour are nv12_resolve's
// (yuv_resolve.hlsli).

#define PH_CURVE_TEXTURE t1
#define PH_CURVE_SAMPLER s1
#include "yuv_resolve.hlsli"

Texture2D pairMap : register(t0, space2);
SamplerState pairSmp : register(s0, space2);

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    const int2 pixel = min(int2(input.uv * size.xy), int2(size.xy) - 1);
    const int pairs = (int(size.x) + 1) / 2;
    const int pair = pixel.x / 2;
    const float4 texel = pairMap.Load(int3(pair, pixel.y, 0));

    const bool second = (pixel.x & 1) != 0;
    const float luma = second ? texel.a : texel.g;
    float2 chroma = texel.rb;
    if (second)
    {
        const float4 next = pairMap.Load(int3(min(pair + 1, pairs - 1), pixel.y, 0));
        chroma = 0.5 * (chroma + next.rb);
    }
    return resolveOutput(decodeYcc(luma, chroma));
}
