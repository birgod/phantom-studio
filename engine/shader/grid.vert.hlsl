cbuffer VertGridBlock : register(b0, space1)
{
    float4x4 invVP;
};

struct Output
{
    float3 nearWorld : TEXCOORD0;
    float3 farWorld : TEXCOORD1;
    float4 position : SV_Position;
};

Output main(uint vertexIndex : SV_VertexID)
{
    // Full-screen quad using vertex index — no vertex buffer needed.
    const float2 ndc[6] = {
        float2(-1.0, -1.0), float2( 1.0, -1.0), float2( 1.0,  1.0),
        float2(-1.0, -1.0), float2( 1.0,  1.0), float2(-1.0,  1.0)
    };
    float2 pos = ndc[vertexIndex];

    float4 n = mul(invVP, float4(pos, 0.0, 1.0));
    float4 f = mul(invVP, float4(pos, 1.0, 1.0));

    Output output;
    output.nearWorld = n.xyz / n.w;
    output.farWorld = f.xyz / f.w;
    output.position = float4(pos, 0.0, 1.0);
    return output;
}
