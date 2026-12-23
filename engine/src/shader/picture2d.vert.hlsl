// A drawing of outlines (PhPictureShape2d): where the corner is in the paint
// of its shape goes with it.
cbuffer TransformBlock : register(b0, space1)
{
    float4x4 mvp;
};

struct Input
{
    float2 position : TEXCOORD0;
    // xy: the place in the paint, z: the row of its colours, w: its kind.
    float4 paint : TEXCOORD1;
};

struct Output
{
    float2 place : TEXCOORD0;
    nointerpolation float2 paint : TEXCOORD1;
    float4 position : SV_Position;
};

Output main(Input input)
{
    Output output;
    output.place = input.paint.xy;
    output.paint = input.paint.zw;
    output.position = mul(mvp, float4(input.position, 0.0, 1.0));
    return output;
}
