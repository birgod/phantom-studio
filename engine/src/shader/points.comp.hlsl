// Makes points that stay on the GPU (PhPointOps): of something else, or of
// other points, one of each. What it makes them of is one of PH_POINTS_*.

#include "particle_hash.hlsli"
#include "gradient_noise.hlsli"
#include "points.hlsli"

#if defined(PH_POINTS_FROM_DEPTH)
ByteAddressBuffer depths : register(t0, space0);
ByteAddressBuffer picture : register(t1, space0);
// Of each point to be: x and y at a depth of 1.
ByteAddressBuffer rays : register(t2, space0);
#elif defined(PH_POINTS_FROM_MESH)
// PhMeshVertexLayout, and PhMeshSurfaceTable's triangles.
ByteAddressBuffer sourceVertices : register(t0, space0);
#define PH_VERTICES_OF_MESH
#ifdef PH_POINTS_ON_SURFACE
ByteAddressBuffer sourceTriangles : register(t1, space0);
#define PH_SURFACE_OF_MESH
#endif
#else
// PhPointCloud::PackedPoint, or points.
ByteAddressBuffer given : register(t0, space0);
#endif
#include "surface_points.hlsli"

RWByteAddressBuffer made : register(u0, space1);

cbuffer Params : register(b0, space2)
{
    float4x4 move;
    // x: how many; y: where the first of them goes; z: the seed; w: triangles
    // there are, or the points in a row of a depth image.
    uint4 counts;
    // What each kind says it is.
    uint4 how;
    float4 a;
    float4 b;
    float4 c;
    float4 d;
};

#ifdef PH_POINTS_FROM_DEPTH
uint byteAt(ByteAddressBuffer from, uint at)
{
    return (from.Load(at & ~3u) >> ((at & 3u) * 8)) & 0xff;
}

// how: x: every how manyth pixel; y: pixels in a row; z: bytes of the colour's
// pixel, 0 without one; w: where red, green and blue are in it, two bits each.
// a.xy: the nearest and the farthest that count.
Point pointFrom(uint i)
{
    Point p = newPoint();
    const uint2 at = uint2(i % counts.w, i / counts.w) * how.x;
    const uint pixel = at.y * how.y + at.x;
    const float z = asfloat(depths.Load(pixel * 4));
    if (!(z > 0.0) || !isNumber(z.xxx) || z < a.x || z > a.y) {
        p.size = 0;
        return p;
    }
    p.position = float3(asfloat(rays.Load2(i * 8)) * z, z);
    p.intensity = z;
    if (how.z != 0) {
        const uint first = pixel * how.z;
        p.color.rgb = float3(byteAt(picture, first + (how.w & 3)),
                             byteAt(picture, first + ((how.w >> 2) & 3)),
                             byteAt(picture, first + ((how.w >> 4) & 3))) / 255.0;
    }
    return p;
}
#elif defined(PH_POINTS_FROM_MESH)
// how: x: its vertices are packed.
Point pointFrom(uint i)
{
    Point p = newPoint();
    float3 normal;
#ifdef PH_POINTS_ON_SURFACE
    Random random = randomOf(i, counts.z, 0);
    surfacePointOf(random, counts.w, how.x != 0, p.position, normal, p.color);
#else
    const MeshVertex v = meshVertexAt(i, how.x != 0);
    p.position = v.position;
    normal = v.normal;
    p.color = v.color;
#endif
    const float size = length(normal);
    if (size > 1e-20)
        p.rotation = turnUpTo(normal / size);
    return p;
}
#elif defined(PH_POINTS_FROM_CLOUD)
Point pointFrom(uint i)
{
    Point p = newPoint();
    p.position = asfloat(given.Load3(i * 20));
    p.color = unpackColor(given.Load(i * 20 + 12));
    p.intensity = asfloat(given.Load(i * 20 + 16));
    return p;
}
#elif defined(PH_POINTS_TRANSFORM)
// a: the turn alone; b.x: times the size.
Point pointFrom(uint i)
{
    Point p = loadPoint(given, i);
    p.position = mul(move, float4(p.position, 1.0)).xyz;
    p.velocity = mul((float3x3)move, p.velocity);
    p.rotation = turnAfter(a, p.rotation);
    p.size *= b.x;
    return p;
}
#elif defined(PH_POINTS_NOISE)
// Each octave is half the last one's size and half as strong.
float noiseOf(float3 at)
{
    float sum = 0.0, whole = 0.0, weight = 1.0;
    for (uint octave = 0; octave < how.y; ++octave) {
        sum += weight * noiseAt(at).w;
        whole += weight;
        weight *= 0.5;
        at = at * 2.0 + float3(17.3, 5.9, 41.1);
    }
    return clamp(sum / whole, -1.0, 1.0);
}

// how: x: the target (PhPointNoiseTarget); y: octaves. a.xyz: how far;
// a.w: one over the scale. b.xyz: where the seed is; b.w: the phase.
Point pointFrom(uint i)
{
    Point p = loadPoint(given, i);
    const float3 at = p.position * a.w + b.xyz;
    // Along a way of its own through the noise, none of its axes: along one,
    // points in a row would do the same one after the other.
    const float3 gone = float3(0.36, 0.80, 0.48) * b.w;
    if (how.x == 0) {
        p.position += a.xyz * float3(noiseOf(at + gone),
                                     noiseOf(at.yzx + float3(71.3, 13.7, 37.9) + gone),
                                     noiseOf(at.zxy + float3(29.1, 83.3, 59.7) + gone));
    } else if (how.x == 1) {
        p.position += a.xyz * clamp(curl(at, b.w) * 0.5, -1.0, 1.0);
    } else {
        p.size *= max(1.0 + a.x * noiseOf(at + gone), 0.0);
    }
    return p;
}
#elif defined(PH_POINTS_FILTER)
// how: x: by what (PhPointFilterBy); y: the others. a.xyz: the middle, or a
// colour; a.w: the radius, how far from the colour, or the share. b: half the
// size, or a range.
Point pointFrom(uint i)
{
    Point p = loadPoint(given, i);
    bool stays;
    if (how.x == 0) {
        stays = all(abs(p.position - a.xyz) <= b.xyz);
    } else if (how.x == 1) {
        stays = distance(p.position, a.xyz) <= a.w;
    } else if (how.x == 2) {
        stays = distance(p.color.rgb, a.xyz) <= a.w * sqrt(3.0);
    } else if (how.x == 3) {
        stays = p.intensity >= b.x && p.intensity <= b.y;
    } else {
        Random random = randomOf(i, counts.z, 1);
        stays = next(random) < a.w;
    }
    if (stays == (how.y != 0))
        p.size = 0;
    return p;
}
#elif defined(PH_POINTS_COLOR)
// how: x: by what (PhPointColorBy); y: on the colour it has. a, b: the two
// colours. c.xyz: the middle; c.w: how much of it. d.xy: the range.
Point pointFrom(uint i)
{
    Point p = loadPoint(given, i);
    float value = 0.0;
    if (how.x >= 1 && how.x <= 3)
        value = p.position[how.x - 1];
    else if (how.x == 4)
        value = distance(p.position, c.xyz);
    else if (how.x == 5)
        value = length(p.velocity);
    else if (how.x == 6)
        value = p.intensity;
    float part = 0.0;
    if (how.x != 0) {
        const float from = d.x, across = d.y - d.x;
        part = across != 0.0 ? saturate((value - from) / across)
                             : (value >= from ? 1.0 : 0.0);
    }
    float4 color = lerp(a, b, part);
    if (how.y != 0)
        color *= p.color;
    p.color = lerp(p.color, color, c.w);
    return p;
}
#endif

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x < counts.x)
        storePoint(made, counts.y + id.x, pointFrom(id.x));
}
