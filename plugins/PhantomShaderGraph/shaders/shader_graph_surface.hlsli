#ifndef PH_SHADER_GRAPH_SURFACE_HLSLI
#define PH_SHADER_GRAPH_SURFACE_HLSLI

// A graph of a 3D surface: its colours are linear light.

// The UV map's, whatever it is wrapped around.
float phGraphAspect() { return 1.0; }

float3 phGraphToSignal(float3 color)
{
    return pow(max(color, 0.0), 1.0 / 2.2);
}
float3 phGraphFromSignal(float3 signal) { return pow(max(signal, 0.0), 2.2); }

#include "shader_graph.hlsli"

// surface.vert.hlsl's outputs.
struct PhGraphInput
{
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float4 color : TEXCOORD3;
};

// Where on the surface the pixel is, in world space.
struct PhGraphPoint
{
    float3 position;
    float3 normal; // normalized
    float3 view;   // to the camera, normalized
    float2 uv;
    float4 color; // the vertex's
};

PhGraphPoint phGraphPoint(PhGraphInput input)
{
    PhGraphPoint at;
    at.position = input.position;
    at.normal = normalize(input.normal);
    at.view = normalize(phCamera.xyz - input.position);
    at.uv = input.uv;
    at.color = input.color;
    return at;
}

float phGraphTime() { return phCamera.w; }

// A picture is authored for display; a float texture holds linear light already
// (surface.frag.hlsl's baseColorToLinear).
float4 phGraphColor(float4 sampled, int slot)
{
    if ((phTextures.y >> slot) & 1)
        return sampled;
    return float4(pow(max(sampled.rgb, 0.0), (float3)2.2), sampled.a);
}

float4 phGraphData(float4 sampled, int slot) { return sampled; }

// A normal map's normal in world space, on a frame from screen-space
// derivatives: a mesh needs no authored tangents (surface.frag.hlsl's
// surfaceNormal).
float3 phGraphNormalMap(PhGraphPoint at, float2 uv, float3 sampled,
                        float strength)
{
    float3 tangentNormal = sampled * 2.0 - 1.0;
    tangentNormal.xy *= strength;
    float3 Q1 = ddx(at.position);
    float3 Q2 = ddy(at.position);
    float2 st1 = ddx(uv);
    float2 st2 = ddy(uv);
    // The same everywhere on the pixel's surroundings: no direction to lean in.
    float3 T = phGraphNormalize(Q1 * st2.y - Q2 * st1.y, (float3)0.0);
    float3 B = -phGraphNormalize(cross(at.normal, T), (float3)0.0);
    return phGraphNormalize(
        mul(tangentNormal, float3x3(T, B, at.normal)), at.normal);
}

#endif // PH_SHADER_GRAPH_SURFACE_HLSLI
