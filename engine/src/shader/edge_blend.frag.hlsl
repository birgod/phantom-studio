#include "colorspace.hlsli"
#include "dither.hlsli"
#include "edgeblend.hlsli"
#include "made_smaller.hlsli"

Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);

cbuffer BlendBlock : register(b0, space3)
{
    float4 widths; // L, R, T, B blend widths (normalized; 0 = off)
    float4 gammas; // L, R, T, B ramp gammas
    float4 signal; // x = PhOutputSignal: 0 picture, 1 fill, 2 unshaped fill, 3 key
    // x: 1 when the texture holds linear light (an HDR scene's canvas). An SDR
    // output gets that toned down and encoded first. y: 1 when the texture's
    // colour is not premultiplied. z: 1 when the target has steps of 8 bits,
    // w: which way what is between them is dithered (phLightTo8).
    float4 source;
    // What the output carries: x = transfer (PH_TRANSFER_*), y = primaries.
    // SDR is the signal as a canvas holds it; PQ and HLG are encoded here, and
    // linear light is left as it is.
    // z: 1 to leave an HDR layer as light -- drawn into the compositor's
    // float accumulator, which is encoded once all the layers are in it.
    float4 output;
};

struct Input
{
    float2 texCoord : TEXCOORD0;
    float2 blendCoord : TEXCOORD1;
    float4 position : SV_Position;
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

// A layer for an HDR output, which carries light encoded (PQ or HLG) rather
// than a power law: the canvas's colour as light -- an SDR one decoded, its
// white reference white -- with its coverage divided out, scaled by the edge
// blend there, and encoded -- or left as light (output.z), for the
// accumulator. The modes are the SDR ones', taken in light.
float3 encodeHdr(float3 light)
{
    if (output.z > 0.5)
        return light;
    return linearToSignal(light, (int)output.x, (int)output.y);
}

float4 toHdr(float4 texColor, float factor, int mode)
{
    float alpha = saturate(texColor.a);
    if (mode == 3)
        return float4((float3)(alpha * factor), 1.0);

    // Premultiplied: the colour is already scaled by its coverage, and a
    // power law cannot be taken of it as it is.
    float3 rgb = alpha > 0.0 ? texColor.rgb / alpha : texColor.rgb;
    float3 light = source.x > 0.5 ? max(rgb, 0.0) : pow(max(rgb, 0.0), 2.2);
    if (mode == 2)
        return float4(encodeHdr(light * factor), 1.0);
    float3 shaped = (alpha > 0.0 ? light * alpha : light) * factor;
    return float4(encodeHdr(shaped), mode == 1 ? 1.0 : alpha);
}

float4 main(Input input) : SV_Target
{
    float4 texColor = phMadeSmaller(colorMap, colorSmp, input.texCoord);
    if (source.y > 0.5)
        texColor.rgb *= saturate(texColor.a);
    float factor = phEdgeBlend(input.blendCoord, widths, gammas);
    int mode = (int)signal.x;
    if ((int)output.x != PH_TRANSFER_SDR)
        return toHdr(texColor, factor, mode);

    if (source.x > 0.5)
        texColor = linearToSdr(texColor);
    // Fill and key are opaque pictures of their own, on cables that carry no
    // alpha. A canvas holds its colour premultiplied, so a fill is that as it is.
    // A pixel of either is dithered alike, so a fill stays within its key.
    float4 shown = float4(texColor.rgb * factor, 1.0);
    if (mode == 0)
        shown.a = texColor.a;
    else if (mode == 2)
        shown.rgb = (texColor.a > 0.0 ? saturate(texColor.rgb / texColor.a)
                                      : (float3)0.0) * factor;
    else if (mode == 3)
        shown.rgb = (float3)(texColor.a * factor);
    // Of a picture of 8 bits too, which has values between its steps once it is
    // drawn in another size or dimmed. Those it has as it is stay.
    return source.z > 0.5
               ? phLightTo8(shown, input.position.xy, source.w)
               : shown;
}
