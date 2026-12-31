// Straight alpha -> premultiplied, clamped to what a display shows.
//
// The engine keeps colour and alpha apart; a UI compositor blends what it is
// handed as if the colour had already been multiplied by the alpha. Run once
// on the way out to one, so a texture with transparency looks there as it does
// in a scene, rather than glowing wherever it is partly see-through.

#include "colorspace.hlsli"
#include "dither.hlsli"

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer PremultiplyBlock : register(b0, space3)
{
    // x: 1 when the source holds linear light (a float texture): the panel is
    // an SDR picture, so it is toned down and encoded first. y: 1 when it has
    // steps between those of 8 bits, which the panel has.
    int4 source;
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    float4 color = sourceMap.Sample(sourceSmp, input.uv);
    if (source.x != 0)
        color.rgb = pow(toneMapToSdr(color.rgb), 1.0 / 2.2);
    // Saturated first: a float source can hold more than a display's white,
    // and multiplying that by the alpha would let it through in part.
    color = saturate(color);
    color.rgb *= color.a;
    return source.y != 0 ? phLightTo8(color, input.position.xy) : color;
}
