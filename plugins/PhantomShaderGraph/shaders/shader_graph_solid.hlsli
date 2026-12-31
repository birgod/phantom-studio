#ifndef PH_SHADER_GRAPH_SOLID_HLSLI
#define PH_SHADER_GRAPH_SOLID_HLSLI

// A graph of a solid: how far each place is from it, in its own space, and what
// it is made of there. The generated shader defines phSolidGraph; this goes
// along the ray of each pixel by it, no further at once than the nearest thing
// is, until something is there. Its colours are linear light.
//
// With PH_SOLID_DEPTH the depth comes of it, and how far it moved, and nothing
// is lit. With
// PH_SOLID_FIELD no ray is gone along: it is asked at the corners of a grid.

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

// Upright, `height` from end to end with its round ends.
float phSolidCapsule(float3 p, float height, float radius)
{
    const float straight = max(height * 0.5 - radius, 0.0);
    p.y -= clamp(p.y, -straight, straight);
    return length(p) - radius;
}

// Upright.
float phSolidCylinder(float3 p, float height, float radius, float rounding)
{
    const float halfway = max(height, 0.0) * 0.5;
    const float r = clamp(rounding, 0.0, min(max(radius, 0.0), halfway));
    const float2 q = float2(length(p.xz) - radius, abs(p.y) - halfway) + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

// Lying flat: `radius` to the middle of the ring, which is `thickness` thick.
float phSolidTorus(float3 p, float radius, float thickness)
{
    return length(float2(length(p.xz) - radius, p.y)) - thickness * 0.5;
}

// All that is below a level, `up` being its way out.
float phSolidPlane(float3 p, float3 up, float height)
{
    return dot(p, phGraphNormalize(up, float3(0.0, 1.0, 0.0))) - height;
}

// A sheet that winds through all of space and parts it in two, the same again
// every `size`.
float phSolidGyroid(float3 p, float size, float thickness)
{
    const float k = 6.28318531 / max(size, 1e-4);
    const float3 q = p * k;
    // It changes by no more than the root of 3 along q.
    const float sheet = abs(dot(sin(q), cos(q.yzx))) / (k * 1.7320508);
    return sheet - thickness * 0.5;
}

// The Mandelbulb: the distance (x), and how near its middle a place came on its
// way out (y, 0 to 1), to colour it by.
float2 phSolidBulb(float3 p, float radius, float power, float detail)
{
    const float scale = max(radius, 1e-4);
    const float n = clamp(power, 3.0, 16.0);
    p /= scale;
    // Nothing of it is further out than this, and what is estimated below is
    // too much far from it.
    const float reach = pow(2.0, 1.0 / (n - 1.0));
    const float away = length(p);
    if (away > reach + 0.25)
        return float2((away - reach) * scale, 1.0);
    float3 z = p;
    float slope = 1.0;
    float r = max(away, 1e-6);
    float nearest = r;
    const int turns = (int)clamp(detail, 1.0, 16.0);
    for (int i = 0; i < turns && r < 2.0; ++i)
    {
        const float up = acos(clamp(z.y / r, -1.0, 1.0)) * n;
        const float around = atan2(z.z, z.x) * n;
        slope = pow(r, n - 1.0) * n * slope + 1.0;
        z = pow(r, n) * float3(sin(up) * cos(around), cos(up),
                               sin(up) * sin(around)) + p;
        r = max(length(z), 1e-6);
        nearest = min(nearest, r);
    }
    return float2(0.5 * log(r) * r / slope * scale, saturate(nearest));
}

// ── Where a shape is asked about ─────────────────────────────────────────────

// Turned back by degrees round an axis. Angles are as the editor shows a
// node's.
float3 phSolidUnturnX(float3 p, float degrees)
{
    float s, c;
    sincos(radians(degrees), s, c);
    return float3(p.x, c * p.y + s * p.z, c * p.z - s * p.y);
}
float3 phSolidUnturnY(float3 p, float degrees)
{
    float s, c;
    sincos(radians(degrees), s, c);
    return float3(c * p.x - s * p.z, p.y, s * p.x + c * p.z);
}
float3 phSolidUnturnZ(float3 p, float degrees)
{
    float s, c;
    sincos(radians(degrees), s, c);
    return float3(c * p.x + s * p.y, c * p.y - s * p.x, p.z);
}

float3 phSolidUnplace(float3 p, float3 move, float3 turn, float scale)
{
    p = phSolidUnturnY(p - move, turn.y);
    p = phSolidUnturnZ(phSolidUnturnX(p, turn.x), turn.z);
    return p / max(scale, 1e-4);
}

// Which copy a place is of, along one axis, counted from 0 where there are
// `count` of them, and from the middle where they go on for ever.
float phSolidCopy(float p, float spacing, float count)
{
    if (spacing <= 0.0)
        return 0.0;
    if (count < 0.5)
        return round(p / spacing);
    return clamp(round(p / spacing + (count - 1.0) * 0.5), 0.0, count - 1.0);
}
float phSolidInCopy(float p, float copy, float spacing, float count)
{
    if (spacing <= 0.0)
        return p;
    return p - (copy - (count < 0.5 ? 0.0 : (count - 1.0) * 0.5)) * spacing;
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

// How far out of a box, `halves` from its middle to its sides.
float phSolidOutOfBox(float3 position, float3 halves)
{
    const float3 q = abs(position) - halves;
    return length(max(q, 0.0)) + min(max(q.x, max(q.y, q.z)), 0.0);
}

// Cut off at the box, which closes what reaches out of it.
float phSolidDistance(float3 position)
{
    const float shape = phSolidGraph(phSolidPoint(position)).distance;
    // A graph may come to no number at all: nothing is there. By its bits, for
    // a compiler may take it that there are none such.
    const bool isNumber = (asuint(shape) & 0x7fffffff) < 0x7f800000;
    return isNumber ? max(shape, phSolidOutOfBox(position, phSolidSize.xyz)) : 1e6;
}

#ifdef PH_SOLID_FIELD

// Where the grid is, instead of an eye and of how to go along a ray
// (PhShaderGraphProgram).
#define phSolidFirst phSolidEye.xyz
#define phSolidCell phSolidEye.w
#define phSolidCorners uint3(phSolidMarch.xyz)
#define phSolidLeastUnit phSolidMarch.w

RWByteAddressBuffer phSolidField : register(u0, space1);

// Of the shape alone, not cut off at the box. In metres, and no more than it
// changes by: where the solid's space is stretched one way more than another
// this is too little.
float phSolidMetres(float3 metres)
{
    const float3 position = mul(phSolidFromWorld, float4(metres, 1.0)).xyz;
    const float shape = phSolidGraph(phSolidPoint(position)).distance;
    const bool isNumber = (asuint(shape) & 0x7fffffff) < 0x7f800000;
    return isNumber ? shape * phSolidLeastUnit : 1e6;
}

[numthreads(4, 4, 4)]
void main(uint3 corner : SV_DispatchThreadID)
{
    const uint3 corners = phSolidCorners;
    if (any(corner >= corners))
        return;
    const float cell = phSolidCell;
    const float3 at = phSolidFirst + float3(corner) * cell;
    const float most = length(float3(corners)) * cell;
    float away = phSolidMetres(at);
    // A graph gives what is near enough to go along a ray by. Near the surface
    // what counts is where that is: by how fast the distance changes there. One
    // that changes too fast is too far everywhere.
    const float reach = cell * 0.25;
    float3 across = 0.0;
    float steepest = 0.0;
    for (int axis = 0; axis < 3; ++axis)
    {
        float3 off = 0.0;
        off[axis] = reach;
        const float up = phSolidMetres(at + off);
        const float down = phSolidMetres(at - off);
        // Where the graph has no number there is no telling.
        if (max(abs(up), abs(down)) >= 1e6)
            continue;
        across[axis] = (up - down) / (2.0 * reach);
        // Where two sides are as near, the middle of both is too little.
        steepest = max(steepest, max(abs(up - away), abs(down - away)) / reach);
    }
    const float least = lerp(0.1, 1.0, saturate(abs(away) / cell - 1.0));
    const float there =
        abs(away) / max(max(length(across), steepest), least);
    away = sign(away) * min(there, max(abs(away), 2.0 * cell));
    // As phSolidDistance has it.
    const float3 stretch = float3(phSolidToWorld[0][0], phSolidToWorld[1][1],
                                  phSolidToWorld[2][2]);
    away = max(away, phSolidOutOfBox(at, phSolidSize.xyz * stretch));
    phSolidField.Store(4 * (corner.x + corners.x * (corner.y + corners.y * corner.z)),
                       asuint(clamp(away, -most, most)));
}

#else // PH_SOLID_FIELD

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

cbuffer PhSolidWas : register(b1, space3)
{
    float4x4 phSolidToClipBefore; // both where they were
    float4 phSolidMetresAway;     // to how far along the view it is
};

// How far it came in the picture, as mesh_motion.frag.hlsl. Where only the
// depth is wanted the colour is of no use, but there is a target for one.
float4 main(PhGraphInput input, out float depth : SV_Depth) : SV_Target
{
    float3 seenAlong;
    const float4 met = float4(phSolidMet(input, seenAlong, depth), 1.0);
    const float4 now = mul(phSolidToClip, met);
    const float4 before = mul(phSolidToClipBefore, met);
    return float4(now.xy / now.w - before.xy / max(before.w, 1e-3),
                  dot(phSolidMetresAway, met), 1.0);
}

#else

float4 phGraphDeclared(); // the generated shader's

float4 main(PhGraphInput input, out float depth : SV_Depth) : SV_Target
{
    // Never so for a solid.
    if (phTextures.w != 0)
    {
        depth = 0.0;
        return phGraphDeclared();
    }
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
    surface.coatDarkening = 0.0;
    surface.coatColor = (float3)1.0;
    surface.coatAnisotropy = 0.0;
    surface.coatTangent = float3(1.0, 0.0, 0.0);
    surface.filmWeight = 0.0;
    surface.filmThickness = 0.0;
    surface.filmIor = 1.4;
    surface.fuzzWeight = 0.0;
    surface.fuzzColor = (float3)1.0;
    surface.fuzzRoughness = 0.5;
    surface.anisotropy = 0.0;
    surface.tangent = float3(1.0, 0.0, 0.0);
    surface.retroreflection = 0.0;
    surface.thin = 0.0;
    surface.thinColor = (float3)0.0;
    surface.thinThrough = 0.0;
    surface.occlusion = 1.0;
    // A normal goes by the inverse of what places go by, transposed.
    surface.normal =
        normalize(mul(phSolidNormal(met), (float3x3)phSolidFromWorld));
    surface.coatNormal = surface.normal;
    surface.emission = solid.emission;
    const float3 world = mul(phSolidToWorld, float4(met, 1.0)).xyz;
    return float4(phFogged(phShadePbr(surface, world, -seenAlong), world),
                  1.0);
}

#endif // PH_SOLID_DEPTH
#endif // PH_SOLID_FIELD

#endif // PH_SHADER_GRAPH_SOLID_HLSLI
