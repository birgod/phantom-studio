// A copy that converts what the texture holds (PhColorConvertBlit): linear
// light into an SDR signal -- toned down to fit, then 2.2-encoded -- or a
// signal into linear light. The colour is premultiplied, as a canvas's is, so
// its coverage is divided out around the conversion.

#include "colorspace.hlsli"

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer ConvertBlock : register(b0, space3)
{
    int4 colorSpaces; // x: 1 = source is linear light, y: 1 = target takes it
};

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    float4 color = sourceMap.Sample(sourceSmp, input.uv);
    const bool sourceLinear = colorSpaces.x != 0;
    const bool targetLinear = colorSpaces.y != 0;
    if (sourceLinear == targetLinear)
        return color;

    float alpha = saturate(color.a);
    float3 rgb = alpha > 0.0 ? color.rgb / alpha : color.rgb;
    if (targetLinear)
        rgb = pow(max(rgb, 0.0), 2.2);
    else
        rgb = pow(toneMapToSdr(rgb), 1.0 / 2.2);
    return float4(rgb * alpha, alpha);
}
