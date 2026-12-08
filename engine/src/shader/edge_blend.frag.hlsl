#include "colorspace.hlsli"
#include "edgeblend.hlsli"

Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);

cbuffer BlendBlock : register(b0, space3)
{
    float4 widths; // L, R, T, B blend widths (normalized; 0 = off)
    float4 gammas; // L, R, T, B ramp gammas
    float4 signal; // x = PhOutputSignal: 0 picture, 1 fill, 2 unshaped fill, 3 key
    // x: 1 when the texture holds linear light (an HDR scene's canvas). The
    // output is an SDR signal, so that is toned down and encoded first.
    float4 source;
};

struct Input
{
    float2 texCoord : TEXCOORD0;
    float2 blendCoord : TEXCOORD1;
};

// A premultiplied colour of linear light as the SDR signal, still
// premultiplied: the coverage is divided out around the conversion.
float4 linearToSdr(float4 color)
{
    float alpha = saturate(color.a);
    float3 rgb = alpha > 0.0 ? color.rgb / alpha : color.rgb;
    rgb = pow(toneMapToSdr(rgb), 1.0 / 2.2);
    return float4(rgb * alpha, alpha);
}

float4 main(Input input) : SV_Target
{
    float4 texColor = colorMap.Sample(colorSmp, input.texCoord);
    if (source.x > 0.5)
        texColor = linearToSdr(texColor);
    float factor = phEdgeBlend(input.blendCoord, widths, gammas);
    // Fill and key are opaque pictures of their own, on cables that carry no
    // alpha. A canvas holds its colour premultiplied, so a fill is that as it is.
    int mode = (int)signal.x;
    if (mode == 1)
        return float4(texColor.rgb * factor, 1.0);
    if (mode == 2)
        return float4((texColor.a > 0.0 ? saturate(texColor.rgb / texColor.a)
                                        : (float3)0.0) * factor, 1.0);
    if (mode == 3)
        return float4((float3)(texColor.a * factor), 1.0);
    return float4(texColor.rgb * factor, texColor.a);
}
