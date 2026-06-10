cbuffer TransformBlock : register(b0, space1)
{
    float4x4 mvp;
};

struct Output
{
    float4 position : SV_Position;
};

Output main(float2 inPosition : TEXCOORD0)
{
    Output output;
    output.position = mul(mvp, float4(inPosition, 0.0, 1.0));
    return output;
}
