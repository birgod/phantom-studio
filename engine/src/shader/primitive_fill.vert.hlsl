cbuffer FrameBlock : register(b0, space1)
{
    float4x4 viewProjection;
};

struct Output
{
    float4 position : SV_Position;
    float4 color : TEXCOORD0;
};

Output main(float3 inPosition : TEXCOORD0, float4 inColor : TEXCOORD1)
{
    Output output;
    output.position = mul(viewProjection, float4(inPosition, 1.0));
    output.color = inColor;
    return output;
}
