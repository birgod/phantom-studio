cbuffer TransformBlock : register(b0, space1)
{
    float4x4 mvp;
};

struct Input
{
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 color : TEXCOORD2;
    float2 texCoord : TEXCOORD3;
};

struct Output
{
    float4 vertexColor : TEXCOORD0;
    float2 texCoord : TEXCOORD1;
    float4 position : SV_Position;
};

Output main(Input input)
{
    Output output;
    output.vertexColor = input.color;
    output.texCoord = input.texCoord;
    output.position = mul(mvp, float4(input.position, 1.0));
    return output;
}
