cbuffer TransformBlock : register(b0, space1)
{
    float4x4 mvp;
};

struct Input
{
    float2 position : TEXCOORD0;
    float2 texCoord : TEXCOORD1;
};

struct Output
{
    float2 texCoord : TEXCOORD0;
    float4 position : SV_Position;
};

Output main(Input input)
{
    Output output;
    output.texCoord = input.texCoord;
    output.position = mul(mvp, float4(input.position, 0.0, 1.0));
    return output;
}
