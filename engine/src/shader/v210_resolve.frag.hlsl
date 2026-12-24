// v210 (10-bit YUV 4:2:2) -> RGB.
//
// The frame is uploaded as an SDI card hands it over: a group of six pixels is
// four 32-bit words of three 10-bit samples (bits 0-9, 10-19, 20-29), in
// UYVY's order -- Cb0 Y0 Cr0 | Y1 Cb1 Y2 | Cr1 Y3 Cb2 | Y4 Cr2 Y5.
// Each pixel unpacks its own samples; as in uyvy_resolve, chroma is sited with
// a pair's first pixel and the second takes the average of its pair's and the
// next. The samples are 0-1023, read as code / 1023: PhYuvResolver sets the
// range in those units.
//
// The bytes are an RGBA16 unorm texture, two texels a group: a 32-bit
// unsigned one would be exact as it is, but the GPU will not sample one. A
// 16-bit unorm value is exact in a float, so each half comes back whole.

#define PH_CURVE_TEXTURE t1
#define PH_CURVE_SAMPLER s1
#include "yuv_resolve.hlsli"

Texture2D<float4> groupMap : register(t0, space2);
SamplerState groupSmp : register(s0, space2);

struct Input
{
    float2 uv : TEXCOORD0;
};

// Two little-endian words from one texel's four 16-bit halves.
uint2 wordsOf(float4 halves)
{
    const uint4 h = uint4(round(halves * 65535.0));
    return uint2(h.x | (h.y << 16), h.z | (h.w << 16));
}

// Group `index` of row `row`: its four words.
uint4 groupAt(int index, int row)
{
    return uint4(wordsOf(groupMap.Load(int3(index * 2, row, 0))),
                 wordsOf(groupMap.Load(int3(index * 2 + 1, row, 0))));
}

// Sample `index` (0-11, in the order above) of a group.
uint sampleOf(uint4 group, uint index)
{
    const uint word = index / 3;
    const uint value = word == 0 ? group.x : word == 1 ? group.y : word == 2 ? group.z : group.w;
    return (value >> (10 * (index % 3))) & 0x3ff;
}

// Cb and Cr of pair `pair` (0-2) of a group: samples 4p and 4p + 2.
float2 chromaOf(uint4 group, uint pair)
{
    return float2(sampleOf(group, pair * 4), sampleOf(group, pair * 4 + 2)) / 1023.0;
}

float4 main(Input input) : SV_Target
{
    const int2 pixel = min(int2(input.uv * size.xy), int2(size.xy) - 1);
    const uint inGroup = pixel.x % 6;
    const uint4 group = groupAt(pixel.x / 6, pixel.y);

    // Lumas are the odd samples: Y0 is 1, Y1 3, ... Y5 11.
    const float luma = sampleOf(group, inGroup * 2 + 1) / 1023.0;
    const uint pair = inGroup / 2;
    float2 chroma = chromaOf(group, pair);
    const int pairs = (int(size.x) + 1) / 2;
    const int nextPair = pixel.x / 2 + 1;
    if ((inGroup & 1) != 0 && nextPair < pairs)
    {
        // The next pair: in this group, or the first of the next one.
        const float2 next = pair < 2 ? chromaOf(group, pair + 1)
                                     : chromaOf(groupAt(pixel.x / 6 + 1, pixel.y), 0);
        chroma = 0.5 * (chroma + next);
    }
    return resolveOutput(decodeYcc(luma, chroma));
}
