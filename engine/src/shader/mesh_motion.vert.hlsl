// A mesh that moved, for how far each point of it did in the picture
// (PhMeshMotion).

cbuffer MotionBlock : register(b0, space1)
{
    float4x4 now;    // from the mesh to the picture
    float4x4 before; // from the mesh to the picture, both where they were
    float4 metres;   // from the mesh to how far along the view it is
};

struct Input
{
    float3 position : TEXCOORD0;
};

struct Output
{
    float3 isAt : TEXCOORD0; // x, y and w
    float3 wasAt : TEXCOORD1;
    float metres : TEXCOORD2;
    float4 position : SV_Position;
};

Output main(Input input)
{
    const float4 at = float4(input.position, 1.0);
    Output output;
    output.position = mul(now, at);
    output.isAt = output.position.xyw;
    output.wasAt = mul(before, at).xyw;
    output.metres = dot(metres, at);
    return output;
}
