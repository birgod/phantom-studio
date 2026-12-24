// NV12 (YUV 4:2:0) -> RGB.
//
// Luma is a full-size R8 texture, the interleaved CbCr pair a half-size RG8
// one; both are addressed by the same normalized coordinate, so the chroma
// sampler's linear filter is what upsamples it. The matrix and range come from
// the frame (PhYuvResolver fills the block), because a video declares its own:
// BT.601 and BT.709 differ enough to shift every saturated colour. So do its
// transfer and primaries, for an HDR one (yuv_resolve.hlsli).
//
// Run once at upload into an RGBA8 (or, for linear light, RGBA16F) texture,
// so nothing downstream has to know the frame arrived this way.

#define PH_CURVE_TEXTURE t2
#define PH_CURVE_SAMPLER s2
#include "yuv_resolve.hlsli"

Texture2D lumaMap : register(t0, space2);
SamplerState lumaSmp : register(s0, space2);
Texture2D chromaMap : register(t1, space2);
SamplerState chromaSmp : register(s1, space2);

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    float luma = lumaMap.Sample(lumaSmp, input.uv).r;
    float2 chroma = chromaMap.Sample(chromaSmp, input.uv).rg;
    return resolveOutput(decodeYcc(luma, chroma));
}
