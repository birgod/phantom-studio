Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);

cbuffer MaterialBlock : register(b0, space3)
{
    float4 tint;
    int4 flags; // flags.x: 1 = sample texture, 0 = tint only
};

struct Input
{
    float2 texCoord : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    float4 texColor = (flags.x != 0)
        ? colorMap.Sample(colorSmp, input.texCoord)
        : (float4)1.0;
    float4 outColor = texColor * tint;
    if (outColor.a < 0.001) discard;
    return outColor;
}
