// Corners of a path, in the picture's pixels (PhVectorRenderer2d).
cbuffer PlaceBlock : register(b0, space1)
{
    float4 view; // the origin of the target, and 2 / its size, Y upwards
};

float4 main(float2 position : TEXCOORD0) : SV_Position
{
    return float4((position - view.xy) * view.zw + float2(-1.0, 1.0), 0.0, 1.0);
}
