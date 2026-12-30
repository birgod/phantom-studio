// Antialiased line/point rendering: each instance is one segment expanded
// to a screen-space quad with round caps (a zero-length segment is a point).
cbuffer FrameBlock : register(b0, space1)
{
    float4x4 viewProjection;
    float2 viewportSize;
    float pixelRatio; // of these pixels to one that widths are in
    float pad;
};

struct Input
{
    float3 p0 : TEXCOORD0;
    float3 p1 : TEXCOORD1;
    float width : TEXCOORD2;
    float4 color : TEXCOORD3;
    float cap : TEXCOORD4; // 0 = round, 1 = butt
    uint vertexId : SV_VertexID;
};

// SV_Position must come after the TEXCOORD varyings: DXC assigns output
// registers in declaration order, and the pixel shader's inputs (which have no
// SV_Position) start at register 0. Declaring SV_Position first would shift the
// TEXCOORDs by one register and break VS/PS linkage on D3D12 (DXIL). SPIR-V is
// unaffected because SV_Position is a builtin there, so this only bites Windows.
struct Output
{
    float4 color : TEXCOORD0;
    float2 pixelPos : TEXCOORD1;
    float4 segment : TEXCOORD2; // xy = p0, zw = p1 (pixels)
    float2 params : TEXCOORD3;  // x = half width, y = cap
    float4 position : SV_Position;
};

static const float kMinW = 1e-3;

Output main(Input input)
{
    float4 c0 = mul(viewProjection, float4(input.p0, 1.0));
    float4 c1 = mul(viewProjection, float4(input.p1, 1.0));

    Output output = (Output)0;

    // Clip against the near plane; cull when fully behind the camera.
    if (c0.w < kMinW && c1.w < kMinW)
    {
        output.position = float4(0.0, 0.0, -1.0, 1.0);
        return output;
    }
    if (c0.w < kMinW)
        c0 = lerp(c0, c1, (kMinW - c0.w) / (c1.w - c0.w));
    else if (c1.w < kMinW)
        c1 = lerp(c1, c0, (kMinW - c1.w) / (c0.w - c1.w));

    float2 s0 = (c0.xy / c0.w * 0.5 + 0.5) * viewportSize;
    float2 s1 = (c1.xy / c1.w * 0.5 + 0.5) * viewportSize;

    float2 dir = s1 - s0;
    float len = length(dir);
    dir = len > 1e-6 ? dir / len : float2(1.0, 0.0);
    float2 normal = float2(-dir.y, dir.x);

    float halfWidth = input.width * pixelRatio * 0.5;

    // Half quad size: half width plus a 1px margin for the SDF feather.
    // Round caps extend past the endpoints; butt caps only need the margin.
    float halfSize = halfWidth + 1.0;
    float capExt = input.cap > 0.5 ? 1.0 : halfSize;

    bool isEnd = input.vertexId >= 2;
    float side = (input.vertexId & 1) ? 1.0 : -1.0;
    float2 s = (isEnd ? s1 : s0) + dir * (isEnd ? capExt : -capExt) +
               normal * (side * halfSize);

    float4 cref = isEnd ? c1 : c0;
    float2 ndc = s / viewportSize * 2.0 - 1.0;

    output.position = float4(ndc * cref.w, cref.z, cref.w);
    output.color = input.color;
    output.pixelPos = s;
    output.segment = float4(s0, s1);
    output.params = float2(halfWidth, input.cap);
    return output;
}
