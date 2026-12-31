// A copy that converts what the texture holds (PhColorConvertBlit): linear
// light into an SDR signal -- toned down to fit, then 2.2-encoded -- or a
// signal into linear light. The colour is premultiplied, as a canvas's is, so
// its coverage is divided out around the conversion -- and stays out of it where a
// straight picture is asked for.

#include "colorspace.hlsli"
#include "dither.hlsli"

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer ConvertBlock : register(b0, space3)
{
    // x: 1 = source is linear light, y: 1 = target takes it,
    // z: 1 = straight alpha out,
    // w: 1 = the target has 8 bits, and the source more
    int4 colorSpaces;
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    float4 color = sourceMap.Sample(sourceSmp, input.uv);
    const bool sourceLinear = colorSpaces.x != 0;
    const bool targetLinear = colorSpaces.y != 0;
    const bool straight = colorSpaces.z != 0;
    if (sourceLinear == targetLinear && !straight)
        return colorSpaces.w != 0 ? phLightTo8(color, input.position.xy) : color;

    float alpha = saturate(color.a);
    float3 rgb = alpha > 0.0 ? color.rgb / alpha : color.rgb;
    if (sourceLinear != targetLinear)
        rgb = targetLinear ? pow(max(rgb, 0.0), 2.2)
                           : pow(toneMapToSdr(rgb), 1.0 / 2.2);
    const float4 converted = float4(straight ? rgb : rgb * alpha, alpha);
    return colorSpaces.w != 0
               ? phLightTo8(converted, input.position.xy)
               : converted;
}
