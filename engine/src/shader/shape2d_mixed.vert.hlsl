// Corners that say how much of a gradient there is, and which colour is added
// to it (PhVertexLayout2d::PosUVMix).
cbuffer TransformBlock : register(b0, space1)
{
    float4x4 mvp;
};

struct Input
{
    float2 position : TEXCOORD0;
    float2 texCoord : TEXCOORD1;
    float2 kept : TEXCOORD2; // of its colour, and of how opaque it is
    float4 added : TEXCOORD3;
};

struct Output
{
    float2 texCoord : TEXCOORD0;
    nointerpolation float2 kept : TEXCOORD1;
    nointerpolation float4 added : TEXCOORD2;
    float4 position : SV_Position;
};

Output main(Input input)
{
    Output output;
    output.texCoord = input.texCoord;
    output.kept = input.kept;
    output.added = input.added;
    output.position = mul(mvp, float4(input.position, 0.0, 1.0));
    return output;
}
