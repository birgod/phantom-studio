// Straight alpha -> premultiplied, clamped to what a display shows.
//
// The engine keeps colour and alpha apart; a UI compositor blends what it is
// handed as if the colour had already been multiplied by the alpha. Run once
// on the way out to one, so a texture with transparency looks there as it does
// in a scene, rather than glowing wherever it is partly see-through.

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    // Saturated first: a float source can hold more than a display's white,
    // and multiplying that by the alpha would let it through in part.
    float4 color = saturate(sourceMap.Sample(sourceSmp, input.uv));
    return float4(color.rgb * color.a, color.a);
}
