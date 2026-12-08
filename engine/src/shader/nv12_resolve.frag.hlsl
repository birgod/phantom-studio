// NV12 (YUV 4:2:0) -> RGB.
//
// Luma is a full-size R8 texture, the interleaved CbCr pair a half-size RG8
// one; both are addressed by the same normalized coordinate, so the chroma
// sampler's linear filter is what upsamples it. The matrix and range come from
// the frame (PhYuvResolver fills the block), because a video declares its own:
// BT.601 and BT.709 differ enough to shift every saturated colour.
//
// Run once at upload into an RGBA8 texture, so nothing downstream has to know
// the frame arrived this way.

Texture2D lumaMap : register(t0, space2);
SamplerState lumaSmp : register(s0, space2);
Texture2D chromaMap : register(t1, space2);
SamplerState chromaSmp : register(s1, space2);

cbuffer YuvBlock : register(b0, space3)
{
    // Rows of the YCbCr -> RGB matrix, applied to (Y, Cb, Cr) once range and
    // offsets are undone.
    float4 toR;
    float4 toG;
    float4 toB;
    // x: luma offset, y: luma scale, z: chroma scale (all in 0-1 units).
    float4 range;
    // The picture's size: unused here, needed by uyvy_resolve, which shares
    // the block.
    float4 size;
};

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    float luma = lumaMap.Sample(lumaSmp, input.uv).r;
    float2 chroma = chromaMap.Sample(chromaSmp, input.uv).rg;

    // 128/255: chroma is stored unsigned around a midpoint.
    float3 ycc = float3((luma - range.x) * range.y,
                        (chroma - 0.50196078431373) * range.z);

    float3 rgb = float3(dot(toR.xyz, ycc), dot(toG.xyz, ycc), dot(toB.xyz, ycc));
    return float4(saturate(rgb), 1.0);
}
