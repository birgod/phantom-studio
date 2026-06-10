Texture2D atlas : register(t0, space2);
SamplerState atlasSmp : register(s0, space2);

cbuffer MaterialBlock : register(b0, space3)
{
    float4 tint;
};

struct Input
{
    float2 texCoord : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    // Raster glyph: coverage stored in the atlas alpha channel.
    float alpha = atlas.Sample(atlasSmp, input.texCoord).a;
    float4 outColor = float4(tint.rgb, tint.a * alpha);
    if (outColor.a < 0.001) discard;
    return outColor;
}
