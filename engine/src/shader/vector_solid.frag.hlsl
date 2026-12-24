cbuffer PaintBlock : register(b0, space3)
{
    float4 color; // premultiplied
};

float4 main() : SV_Target
{
    return color;
}
