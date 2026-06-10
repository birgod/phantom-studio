cbuffer MaterialBlock : register(b0, space3)
{
    float4 tint;
};

float4 main() : SV_Target
{
    float4 outColor = tint;
    if (outColor.a < 0.001) discard;
    return outColor;
}
