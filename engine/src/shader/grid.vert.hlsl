struct Output
{
    float2 ndc : TEXCOORD0;
    float4 position : SV_Position;
};

// Only the NDC crosses the interpolator. The ray is rebuilt per fragment
// instead, because the far end of it is a thousand units out and the hardware
// interpolator is not exact fp32 -- see PhGridRendererComponent3d.
Output main(uint vertexIndex : SV_VertexID)
{
    // Full-screen quad using vertex index — no vertex buffer needed.
    const float2 ndc[6] = {
        float2(-1.0, -1.0), float2( 1.0, -1.0), float2( 1.0,  1.0),
        float2(-1.0, -1.0), float2( 1.0,  1.0), float2(-1.0,  1.0)
    };
    float2 pos = ndc[vertexIndex];

    Output output;
    output.ndc = pos;
    output.position = float4(pos, 0.0, 1.0);
    return output;
}
