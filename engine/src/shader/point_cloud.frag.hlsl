struct Input
{
    float4 color : TEXCOORD0;
    float2 corner : TEXCOORD1;
};

float4 main(Input input) : SV_Target
{
    // A round point is the disc inside its square.
    if (dot(input.corner, input.corner) > 1.0)
        discard;
    return input.color;
}
