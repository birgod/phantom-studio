Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);

cbuffer MaterialBlock : register(b0, space3)
{
    float4 baseColor;
    int4 flags;
};

struct Input
{
    float4 vertexColor : TEXCOORD0;
    float2 texCoord : TEXCOORD1;
};

float4 main(Input input) : SV_Target
{
    float4 texColor = (flags.x != 0)
        ? colorMap.Sample(colorSmp, input.texCoord)
        : (float4)1.0;
    return texColor * baseColor * input.vertexColor;
}
