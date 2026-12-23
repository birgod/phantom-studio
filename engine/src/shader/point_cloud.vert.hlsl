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
    // x: square (0), round (1) or cube (2); y: pointSize is in metres (1) or
    // pixels (0);
    // z: clip-space units per metre across at w = 1, so a size in metres
    // becomes pixels where the point is.
    float4 shape;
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
#ifdef PH_POINTS_IN_FULL
    // Of points that stay on the GPU (points.hlsli): times the size of all,
    // and 0 for one that is not shown.
    float size : TEXCOORD3;
    float4 rotation : TEXCOORD4;
#endif
    uint vertexId : SV_VertexID;
};

#ifdef PH_POINTS_IN_FULL
#include "points.hlsli"
#endif

// The order the original point pipeline was built with on every backend. The
// point size is always one: Vulkan needs it written for a point list, and the
// squares above are what make a point bigger.
struct Output
{
    float4 color : TEXCOORD0;
    // Where in a round point the fragment is, -1..1 across; 0 in a square.
    float2 corner : TEXCOORD1;
    float4 position : SV_Position;
    float pointSize : PSIZE;
};

float4 heightColor(float y)
{
    float t = saturate((y - heightRange.x) / max(heightRange.y - heightRange.x, 0.0001));
    return lerp(float4(0.1, 0.35, 1.0, 1.0), float4(1.0, 0.85, 0.1, 1.0), t);
}

// A cube's corner, for vertex 0..35 of its 36 (6 faces of 2 triangles), from
// -0.5 to 0.5 on each axis; `light` is how lit its face is, from above. Wide
// apart: tone mapping and display encoding squeeze them together again.
float3 cubeCorner(uint vertexId, out float light)
{
    const uint quad[6] = { 0, 1, 2, 2, 1, 3 };
    uint face = vertexId / 6;
    uint c = quad[vertexId % 6];
    float2 uv = float2((c & 1) ? 0.5 : -0.5, (c & 2) ? 0.5 : -0.5);
    float3 normal, across, up;
    if (face == 0) { normal = float3(1, 0, 0); across = float3(0, 0, 1); up = float3(0, 1, 0); light = 0.6; }
    else if (face == 1) { normal = float3(-1, 0, 0); across = float3(0, 0, 1); up = float3(0, 1, 0); light = 0.6; }
    else if (face == 2) { normal = float3(0, 1, 0); across = float3(1, 0, 0); up = float3(0, 0, 1); light = 1.0; }
    else if (face == 3) { normal = float3(0, -1, 0); across = float3(1, 0, 0); up = float3(0, 0, 1); light = 0.3; }
    else if (face == 4) { normal = float3(0, 0, 1); across = float3(1, 0, 0); up = float3(0, 1, 0); light = 0.45; }
    else { normal = float3(0, 0, -1); across = float3(1, 0, 0); up = float3(0, 1, 0); light = 0.45; }
    return normal * 0.5 + across * uv.x + up * uv.y;
}

Output main(Input input)
{
    Output output;
    float light = 1.0;
    float3 position = input.position;
#ifdef PH_POINTS_IN_FULL
    const float size = pointSize * input.size;
#else
    const float size = pointSize;
#endif
    // A cube is pointSize metres a side, in the cloud's own space: a voxel.
    if (shape.x > 1.5)
    {
        float3 corner = cubeCorner(input.vertexId, light) * size;
#ifdef PH_POINTS_IN_FULL
        corner = turnBy(input.rotation, corner);
#endif
        position += corner;
    }
    float4 clip = mul(mvp, float4(position, 1.0));
    output.corner = float2(0.0, 0.0);
    // A size in metres is the pixels it covers where the point is, never less
    // than one: far points stay visible.
    float pixels = shape.y > 0.5
        ? clamp(size * shape.z / (max(clip.w, 1e-5) * heightRange.z), 1.0, 256.0)
        : size;
    if (heightRange.z > 0.0 && shape.x < 1.5) {
        // Strip order: (-,-) (+,-) (-,+) (+,+). Offset after projection, by
        // w, so the square stays the same number of pixels at any distance.
        float2 corner = float2((input.vertexId & 1) ? 0.5 : -0.5,
                               (input.vertexId & 2) ? 0.5 : -0.5);
        clip.xy += corner * pixels * heightRange.zw * clip.w;
        output.corner = shape.x > 0.5 ? corner * 2.0 : float2(0.0, 0.0);
    }
#ifdef PH_POINTS_IN_FULL
    // All its corners in one place, and that outside the picture.
    if (!(input.size > 0.0))
        clip = float4(2.0, 2.0, 2.0, 1.0);
#endif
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
    output.color.rgb *= light;

    return output;
}
