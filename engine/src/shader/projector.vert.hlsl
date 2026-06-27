cbuffer ProjectorTransformBlock : register(b0, space1)
{
    float4x4 mvp;
    float4x4 model;
    float4x4 projectorViewProjection;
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
    float4 projectorClip : TEXCOORD0;
    float4 position : SV_Position;
};

Output main(Input input)
{
    float4 localPosition = float4(input.position, 1.0);
    float4 worldPosition = mul(model, localPosition);

    Output output;
    output.projectorClip = mul(projectorViewProjection, worldPosition);
    output.position = mul(mvp, localPosition);
    return output;
}
