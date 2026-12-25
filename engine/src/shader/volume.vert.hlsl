// The box a volume is in, without a vertex buffer: its cube's 36 corners.

cbuffer BoxBlock : register(b0, space1)
{
    float4x4 toWorld; // of a cube from -0.5 to 0.5
    float4x4 toClip;
};

struct Output
{
    float3 world : TEXCOORD0;
    float4 position : SV_Position;
};

Output main(uint vertexId : SV_VertexID)
{
    // Two triangles, turned the same way as seen from outside on either side.
    static const uint2 kCorners[6] = {uint2(0, 0), uint2(1, 0), uint2(1, 1),
                                      uint2(0, 0), uint2(1, 1), uint2(0, 1)};
    const uint face = vertexId / 6;
    const uint axis = face >> 1;
    const uint side = face & 1;
    const uint2 corner = kCorners[vertexId % 6];
    const float3 on = float3(side, side != 0 ? corner.x : 1 - corner.x, corner.y) - 0.5;
    const float3 at = axis == 0 ? on.xyz : axis == 1 ? on.zxy : on.yzx;

    Output output;
    output.world = mul(toWorld, float4(at, 1.0)).xyz;
    output.position = mul(toClip, float4(at, 1.0));
    return output;
}
