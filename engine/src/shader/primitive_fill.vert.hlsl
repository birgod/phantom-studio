cbuffer FrameBlock : register(b0, space1)
{
    float4x4 viewProjection;
};

// SV_Position must come after the TEXCOORD varyings: DXC assigns output
// registers in declaration order, and the pixel shader's inputs (which have no
// SV_Position) start at register 0. Declaring SV_Position first would shift the
// TEXCOORDs by one register and break VS/PS linkage on D3D12 (DXIL). SPIR-V is
// unaffected because SV_Position is a builtin there, so this only bites Windows.
struct Output
{
    float4 color : TEXCOORD0;
    float4 position : SV_Position;
};

Output main(float3 inPosition : TEXCOORD0, float4 inColor : TEXCOORD1)
{
    Output output;
    output.position = mul(viewProjection, float4(inPosition, 1.0));
    output.color = inColor;
    return output;
}
