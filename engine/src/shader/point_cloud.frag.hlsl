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
#ifdef PH_DEPTH
    // One that is mostly seen through is not in the way.
    if (input.color.a < 0.5)
        discard;
    return (float4)1.0;
#else
    return input.color;
#endif
}
