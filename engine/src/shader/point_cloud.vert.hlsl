cbuffer PointCloudBlock : register(b0, space1)
{
    float4x4 mvp;
    float4 constantColor;
    // xy: the height range the Height mode spans; zw: clip-space units per
    // pixel, (2 / viewport width, 2 / viewport height).
    float4 heightRange;
    float pointSize;
    int colorMode;
    float minIntensity;
    float maxIntensity;
};

// One point per instance. A point list cannot be drawn bigger than a pixel on
// D3D12 or Metal (point size is fixed there), so a point wider than that is a
// screen-aligned square: four vertices of a strip, placed by SV_VertexID. At a
// size of one pixel it is drawn as a point list, one vertex per point, and the
// vertex id is always 0.
struct Input
{
    float3 position : TEXCOORD0;
    float4 color : TEXCOORD1;
    float intensity : TEXCOORD2;
    uint vertexId : SV_VertexID;
};

// The order the original point pipeline was built with on every backend. The
// point size is always one: Vulkan needs it written for a point list, and the
// squares above are what make a point bigger.
struct Output
{
    float4 color : TEXCOORD0;
    float4 position : SV_Position;
    float pointSize : PSIZE;
};

float4 heightColor(float y)
{
    float t = saturate((y - heightRange.x) / max(heightRange.y - heightRange.x, 0.0001));
    return lerp(float4(0.1, 0.35, 1.0, 1.0), float4(1.0, 0.85, 0.1, 1.0), t);
}

Output main(Input input)
{
    Output output;
    float4 clip = mul(mvp, float4(input.position, 1.0));
    if (pointSize > 1.0) {
        // Strip order: (-,-) (+,-) (-,+) (+,+). Offset after projection, by
        // w, so the square stays the same number of pixels at any distance.
        float2 corner = float2((input.vertexId & 1) ? 0.5 : -0.5,
                               (input.vertexId & 2) ? 0.5 : -0.5);
        clip.xy += corner * pointSize * heightRange.zw * clip.w;
    }
    output.position = clip;
    output.pointSize = 1.0;

    if (colorMode == 1) {
        output.color = constantColor;
    } else if (colorMode == 2) {
        float t = saturate((input.intensity - minIntensity) / max(maxIntensity - minIntensity, 0.0001));
        output.color = float4(t, t, t, 1.0);
    } else if (colorMode == 3) {
        output.color = heightColor(input.position.y);
    } else {
        output.color = input.color;
    }

    return output;
}
