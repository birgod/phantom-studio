// UYVY (YUV 4:2:2) -> RGB.
//
// The frame is uploaded as it arrives from a capture card: one RGBA8 texel a
// pair of pixels, holding Cb Y0 Cr Y1. A filter would blend the two pixels of
// a pair and the samples of different kinds, so each pixel reads its texel by
// hand. Chroma is sited with the pair's first pixel; the second, halfway
// between two samples, takes their average (the last pixel of a row repeats
// its pair's). The matrix and range are nv12_resolve's: PhYuvResolver fills
// the block the same way for both.

Texture2D pairMap : register(t0, space2);
SamplerState pairSmp : register(s0, space2);

cbuffer YuvBlock : register(b0, space3)
{
    // Rows of the YCbCr -> RGB matrix, applied to (Y, Cb, Cr) once range and
    // offsets are undone.
    float4 toR;
    float4 toG;
    float4 toB;
    // x: luma offset, y: luma scale, z: chroma scale (all in 0-1 units).
    float4 range;
    // x, y: the picture's width and height in pixels.
    float4 size;
};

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

    // 128/255: chroma is stored unsigned around a midpoint.
    float3 ycc = float3((luma - range.x) * range.y,
                        (chroma - 0.50196078431373) * range.z);

    float3 rgb = float3(dot(toR.xyz, ycc), dot(toG.xyz, ycc), dot(toB.xyz, ycc));
    return float4(saturate(rgb), 1.0);
}
