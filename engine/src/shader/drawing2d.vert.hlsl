// A drawing (PhDrawingShape): each corner has the colour of its mark.
cbuffer TransformBlock : register(b0, space1)
{
    float4x4 mvp;
};

struct Input
{
    float2 position : TEXCOORD0;
    float4 color : TEXCOORD1;
};

struct Output
{
    nointerpolation float4 color : TEXCOORD0;
    float4 position : SV_Position;
};

Output main(Input input)
{
    Output output;
    output.color = input.color;
    output.position = mul(mvp, float4(input.position, 0.0, 1.0));
    return output;
}
