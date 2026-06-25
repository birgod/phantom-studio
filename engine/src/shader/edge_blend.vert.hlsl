cbuffer CropBlock : register(b0, space1)
{
    float4 crop; // xy = source offset, zw = source scale (normalized)
};

struct Input
{
    float2 position : TEXCOORD0; // unit quad in [0,1], (0,0) = top-left
};

struct Output
{
    float2 texCoord : TEXCOORD0;   // cropped sample UV
    float2 blendCoord : TEXCOORD1; // 0..1 across the presented image
    float4 position : SV_Position;
};

Output main(Input input)
{
    Output output;
    output.blendCoord = input.position;
    output.texCoord = crop.xy + input.position * crop.zw;
    // Unit quad -> full viewport NDC (y-down quad to y-up clip).
    output.position =
        float4(input.position.x * 2.0 - 1.0, 1.0 - input.position.y * 2.0, 0.0,
               1.0);
    return output;
}
