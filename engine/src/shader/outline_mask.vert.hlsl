// Selection outline: writes the silhouette of selected meshes into a coverage
// mask. Only the position attribute is consumed.
cbuffer TransformBlock : register(b0, space1)
{
    float4x4 mvp;
};

struct Input
{
    float3 position : TEXCOORD0;
};

struct Output
{
    float4 position : SV_Position;
};

Output main(Input input)
{
    Output output;
    output.position = mul(mvp, float4(input.position, 1.0));
    return output;
}
