#ifndef PH_SHADER_GRAPH_SOLID_HLSLI
#define PH_SHADER_GRAPH_SOLID_HLSLI

// A graph of a solid: how far each place is from it, in its own space, and what
// it is made of there. The generated shader defines phSolidGraph; this goes
// along the ray of each pixel by it, no further at once than the nearest thing
// is, until something is there. Its colours are linear light.
//
// With PH_SOLID_DEPTH only the depth comes of it, and nothing is lit.

// There is no picture it is wrapped in.
float phGraphAspect() { return 1.0; }

float3 phGraphToSignal(float3 color)
{
    return pow(max(color, 0.0), 1.0 / 2.2);
}
float3 phGraphFromSignal(float3 signal) { return pow(max(signal, 0.0), 2.2); }

#include "shader_graph.hlsli"

// A place in the solid's space.
struct PhGraphPoint
{
    float3 position;
    // Across the box, seen from its front (+Z).
    float2 uv;
};

// What there is at a place.
struct PhSolid
{
    float distance; // to the nearest of it, below 0 within
    float3 baseColor;
    float metalness;
    float roughness;
    float3 emission;
};

PhSolid phSolidGraph(PhGraphPoint at);

float phGraphTime() { return phCamera.w; }

// As a surface's (shader_graph_surface.hlsli).
float4 phGraphColor(float4 sampled, int slot)
{
    if ((phTextures.y >> slot) & 1)
        return sampled;
    return float4(pow(max(sampled.rgb, 0.0), (float3)2.2), sampled.a);
}
float4 phGraphData(float4 sampled, int slot) { return sampled; }

// ── Shapes ───────────────────────────────────────────────────────────────────

float phSolidSphere(float3 p, float radius) { return length(p) - radius; }

// `size` is its sides, whole; `rounding` the radius of its edges, no more than
// there is room for.
float phSolidBox(float3 p, float3 size, float rounding)
{
    const float3 halves = max(size, 0.0) * 0.5;
    const float r =
        clamp(rounding, 0.0, min(halves.x, min(halves.y, halves.z)));
    const float3 q = abs(p) - (halves - r);
    return length(max(q, 0.0)) + min(max(q.x, max(q.y, q.z)), 0.0) - r;
}

// ── One with another ─────────────────────────────────────────────────────────

// Both, the distance (x) and how much of b is there (y). Where they are within
// `blend` of being as near they flow into one another.
float2 phSolidUnion(float a, float b, float blend)
{
    if (blend <= 1e-6)
        return b < a ? float2(b, 1.0) : float2(a, 0.0);
    const float ofB = saturate(0.5 + 0.5 * (a - b) / blend);
    return float2(lerp(a, b, ofB) - blend * ofB * (1.0 - ofB), ofB);
}
float2 phSolidIntersect(float a, float b, float blend)
{
    const float2 both = phSolidUnion(-a, -b, blend);
    return float2(-both.x, both.y);
}
// a without b.
float2 phSolidSubtract(float a, float b, float blend)
{
    return phSolidIntersect(a, -b, blend);
}

// ── Finding it ───────────────────────────────────────────────────────────────

PhGraphPoint phSolidPoint(float3 position)
{
    PhGraphPoint at;
    at.position = position;
    at.uv = float2(position.x, -position.y) /
                max(2.0 * phSolidSize.xy, 1e-6) + 0.5;
    return at;
}

// Cut off at the box, which closes what reaches out of it.
float phSolidDistance(float3 position)
{
    const float shape = phSolidGraph(phSolidPoint(position)).distance;
    const float3 q = abs(position) - phSolidSize.xyz;
    const float box =
        length(max(q, 0.0)) + min(max(q.x, max(q.y, q.z)), 0.0);
    // A graph may come to no number at all: nothing is there. By its bits, for
    // a compiler may take it that there are none such.
    const bool isNumber = (asuint(shape) & 0x7fffffff) < 0x7f800000;
    return isNumber ? max(shape, box) : 1e6;
}

float phSolidNear() { return max(phSolidMarch.y, 1e-5); }

// Along `way`, normalized, from `from` metres off `origin` to `to`.
bool phSolidMeet(float3 origin, float3 way, float from, float to,
                 out float at)
{
    const int steps = (int)phSolidMarch.x;
    const float near = phSolidNear();
    float left = 1e6;
    at = from;
    for (int i = 0; i < steps; ++i)
    {
        left = phSolidDistance(origin + way * at);
        if (left < near)
        {
            // The rest of the way: an edge is as sharp as it is, not as near.
            at = min(at + left * phSolidMarch.z, to);
            return true;
        }
        at += left * phSolidMarch.z;
        if (at > to)
            return false;
    }
    // Out of steps along a surface it almost touches: there is no gap there.
    return left < near * 10.0;
}

// The way out of it, in its own space, by how the distance changes round there.
float3 phSolidNormal(float3 position)
{
    const float3 size = phSolidSize.xyz;
    const float reach =
        max(phSolidNear() * 0.25, 1e-4 * max(size.x, max(size.y, size.z)));
    const float2 k = float2(1.0, -1.0);
    return phGraphNormalize(
        k.xyy * phSolidDistance(position + k.xyy * reach) +
        k.yyx * phSolidDistance(position + k.yyx * reach) +
        k.yxy * phSolidDistance(position + k.yxy * reach) +
        k.xxx * phSolidDistance(position + k.xxx * reach),
        float3(0.0, 1.0, 0.0));
}

// surface_vertex.hlsli's, of the back of the box.
struct PhGraphInput
{
    float3 position : TEXCOORD0;
};

// Where the pixel's ray meets the solid, in its own space. What is not met is
// discarded.
float3 phSolidMet(PhGraphInput input, out float3 seenAlong, out float depth)
{
    seenAlong = normalize(phSolidEye.w > 0.5
        ? phSolidEye.xyz : input.position - phSolidEye.xyz);
    // From the back of the box towards the eye, where the ray came in.
    const float3 end =
        mul(phSolidFromWorld, float4(input.position, 1.0)).xyz;
    float3 way = normalize(mul((float3x3)phSolidFromWorld, seenAlong));
    // Along a side of the box it is never through the planes of that side.
    way = float3(abs(way.x) < 1e-7 ? 1e-7 : way.x,
                 abs(way.y) < 1e-7 ? 1e-7 : way.y,
                 abs(way.z) < 1e-7 ? 1e-7 : way.z);
    const float3 enters = (-sign(way) * phSolidSize.xyz - end) / way;
    float from = min(max(enters.x, max(enters.y, enters.z)), 0.0);
    // Not what is nearer than the view begins.
    const float behind = mul(phSolidToClip, float4(end, 1.0)).z;
    const float deeper = mul(phSolidToClip, float4(way, 0.0)).z;
    if (deeper > 0.0)
        from = max(from, -behind / deeper);
    float at;
    if (!phSolidMeet(end, way, from, 0.0, at))
        discard;
    const float3 met = end + way * at;
    const float4 clip = mul(phSolidToClip, float4(met, 1.0));
    depth = saturate(clip.z / clip.w);
    return met;
}

#ifdef PH_SOLID_DEPTH

// The colour is of no use, but there is a target for one.
float4 main(PhGraphInput input, out float depth : SV_Depth) : SV_Target
{
    float3 seenAlong;
    phSolidMet(input, seenAlong, depth);
    return (float4)1.0;
}

#else

float4 main(PhGraphInput input, out float depth : SV_Depth) : SV_Target
{
    float3 seenAlong;
    const float3 met = phSolidMet(input, seenAlong, depth);
    const PhSolid solid = phSolidGraph(phSolidPoint(met));

    PhPbrSurface surface;
    surface.baseColor = max(solid.baseColor, 0.0);
    surface.metalness = saturate(solid.metalness);
    surface.roughness = saturate(solid.roughness);
    surface.diffuseRoughness = 0.0;
    surface.specularWeight = 1.0;
    surface.specularIor = 1.5;
    surface.specularColor = (float3)1.0;
    surface.coatWeight = 0.0;
    surface.coatRoughness = 0.0;
    surface.coatIor = 1.6;
    surface.occlusion = 1.0;
    // A normal goes by the inverse of what places go by, transposed.
    surface.normal =
        normalize(mul(phSolidNormal(met), (float3x3)phSolidFromWorld));
    surface.emission = solid.emission;
    const float3 world = mul(phSolidToWorld, float4(met, 1.0)).xyz;
    return float4(phFogged(phShadePbr(surface, world, -seenAlong), world),
                  1.0);
}

#endif // PH_SOLID_DEPTH

#endif // PH_SHADER_GRAPH_SOLID_HLSLI
