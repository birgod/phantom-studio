// A rectangle of the picture (PhVectorRenderer2d), as a strip of 4.
cbuffer PlaceBlock : register(b0, space1)
{
    float4 view; // the origin of the target, and 2 / its size, Y upwards
    float4 rect; // its least and its most
};

float4 main(uint corner : SV_VertexID) : SV_Position
{
    float2 place = lerp(rect.xy, rect.zw, float2(corner & 1, corner >> 1));
    return float4((place - view.xy) * view.zw + float2(-1.0, 1.0), 0.0, 1.0);
}
