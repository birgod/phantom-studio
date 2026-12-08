// What the YUV resolves share: the block PhYuvResolver fills, the matrix, and
// what the result is written as.

#ifndef PH_YUV_RESOLVE_HLSLI
#define PH_YUV_RESOLVE_HLSLI

#include "colorspace.hlsli"

cbuffer YuvBlock : register(b0, space3)
{
    // Rows of the YCbCr -> RGB matrix, applied to (Y, Cb, Cr) once range and
    // offsets are undone.
    float4 toR;
    float4 toG;
    float4 toB;
    // x: luma offset, y: luma scale, z: chroma scale, w: chroma midpoint (all
    // in the units the textures sample to).
    float4 range;
    // x, y: the picture's width and height in pixels.
    float4 size;
    // x: the signal's transfer, y: its primaries (colorspace.hlsli's numbers);
    // z: 1 to write linear light (an RGBA16F target), 0 to write SDR.
    float4 color;
};

// Y'CbCr as sampled to the signal's R'G'B'.
float3 decodeYcc(float luma, float2 chroma)
{
    float3 ycc = float3((luma - range.x) * range.y, (chroma - range.w) * range.z);
    return float3(dot(toR.xyz, ycc), dot(toG.xyz, ycc), dot(toB.xyz, ycc));
}

// The signal as the target takes it. An SDR BT.709 signal into an SDR target
// is what it always was, untouched; anything else goes through linear light,
// an HDR signal into SDR toned down (toneMapToSdr) and encoded with 2.2.
float4 resolveOutput(float3 signal)
{
    const int transfer = (int)color.x;
    const int primaries = (int)color.y;
    const bool linearOut = color.z > 0.5;
    signal = saturate(signal);
    if (!linearOut && transfer == PH_TRANSFER_SDR && primaries == PH_PRIMARIES_BT709)
        return float4(signal, 1.0);

    const float3 light = signalToLinear(signal, transfer, primaries);
    if (linearOut)
        return float4(light, 1.0);
    const bool hdr = transfer == PH_TRANSFER_PQ || transfer == PH_TRANSFER_HLG;
    const float3 sdr = hdr ? toneMapToSdr(light) : saturate(light);
    return float4(pow(sdr, 1.0 / 2.2), 1.0);
}

#endif
