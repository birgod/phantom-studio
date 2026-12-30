// Takes the copies of a mesh (PhMeshCopies) into the world, as the draws read
// them (placements.hlsli). With PH_COPIES_ON_MESH each stands somewhere on a
// mesh's surface, with PH_COPIES_ON_POINTS on a point of a cloud, with
// PH_COPIES_ON_PARTICLES on a particle. With PH_COPIES_AGAIN they are placed
// already, and the effectors from one that evens them out on go on from there.

#include "particle_hash.hlsli"
#include "gradient_noise.hlsli"

// What effectors that go by a picture look at; white where there is none.
Texture2D picture0 : register(t0, space0);
Texture2D picture1 : register(t1, space0);
Texture2D picture2 : register(t2, space0);
Texture2D picture3 : register(t3, space0);
SamplerState pictureSampler0 : register(s0, space0);
SamplerState pictureSampler1 : register(s1, space0);
SamplerState pictureSampler2 : register(s2, space0);
SamplerState pictureSampler3 : register(s3, space0);
// PhMeshCopy: three rows of a matrix, and a colour as light.
ByteAddressBuffer copies : register(t4, space0);
#if defined(PH_COPIES_ON_MESH)
ByteAddressBuffer sourceVertices : register(t5, space0);
ByteAddressBuffer sourceTriangles : register(t6, space0);
#define PH_SURFACE_OF_MESH
#define PH_EFFECTORS t7
#define PH_NUMBERS t8
#elif defined(PH_COPIES_ON_POINTS)
// PhPointCloud::PackedPoint, or points.hlsli's.
ByteAddressBuffer sourcePoints : register(t5, space0);
#define PH_EFFECTORS t6
#define PH_NUMBERS t7
#elif defined(PH_COPIES_ON_PARTICLES)
// What particle_place.comp.hlsl made of each, oldest first.
ByteAddressBuffer particles : register(t5, space0);
#define PH_EFFECTORS t6
#define PH_NUMBERS t7
#elif defined(PH_COPIES_AGAIN)
// Where they were before any effector; `copies` is where the last pass left
// them.
ByteAddressBuffer rest : register(t5, space0);
#define PH_EFFECTORS t6
#define PH_NUMBERS t7
#else
#define PH_EFFECTORS t5
#define PH_NUMBERS t6
#endif
ByteAddressBuffer effectors : register(PH_EFFECTORS, space0);
// Which each is of all there are, where these are not all of them.
ByteAddressBuffer numbers : register(PH_NUMBERS, space0);
#include "surface_points.hlsli"
#include "points.hlsli"
RWByteAddressBuffer placements : register(u0, space1);
// What springs remember of each copy, 96 bytes, one spring after another.
RWByteAddressBuffer states : register(u1, space1);

cbuffer Params : register(b0, space2)
{
    float4x4 node;
    // From what they stand on to the world.
    float4x4 source;
    // x: how many; y: triangles, or points; z: every how manyth point has one;
    // w: the seed.
    uint4 counts;
    // x: a bit each, they take the colour of where they stand, they are
    // numbered, the mesh is moved in them; y: upright on it; z: the
    // points are in full, turned and sized each, or the mesh's vertices are
    // packed; w: how many effectors there are.
    uint4 how;
    // On particles. x: which of the copies is the first; y: after how many they
    // begin again; z: the slot of the oldest particle; w: how many are alive.
    uint4 window;
    // From the mesh to the copy it is a part of.
    float4x4 own;
    // Which effectors work now, x up to y, of all there are (how.w); z: which
    // time this is, for what springs remember; w: a bit each, they remember
    // nothing, the slots are of particles.
    uint4 part;
    // Of the last time, on particles. x: the slot of the oldest; y: how many have
    // gone since; z: how many were alive. w: how many copies a spring has.
    uint4 were;
};

#include "copy_effectors.hlsli"

// What turns +Y towards `up` by the shortest way.
float3x3 standingOn(float3 up)
{
    // Straight down there is no shortest way.
    if (up.y < -0.9999)
        return float3x3(1, 0, 0, 0, -1, 0, 0, 0, -1);
    const float k = 1.0 / (1.0 + up.y);
    return float3x3(1.0 - up.x * up.x * k, up.x, -up.x * up.z * k,
                    -up.x, up.y, -up.z,
                    -up.x * up.z * k, up.z, 1.0 - up.z * up.z * k);
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i >= counts.x)
        return;
    const uint to = i * 64;
    const uint which = (window.x + i) % window.y;
#if defined(PH_COPIES_AGAIN)
    const uint at = i * 64;
#else
    const uint at = which * 64;
#endif
    const uint number = (how.x & 2) != 0 ? numbers.Load(which * 4) : which;
    const float4x4 copy = float4x4(asfloat(copies.Load4(at)), asfloat(copies.Load4(at + 16)),
                                   asfloat(copies.Load4(at + 32)), float4(0, 0, 0, 1));
    float4 color = asfloat(copies.Load4(at + 48));
#if !defined(PH_COPIES_AGAIN)
    float4x4 place = node;
#endif
    bool there = true;
#if defined(PH_COPIES_ON_MESH) || defined(PH_COPIES_ON_POINTS)
    float3 position;
    float4 tinted;
    float3x3 turned = (float3x3)node;
#if defined(PH_COPIES_ON_MESH)
    Random random = randomOf(number, counts.w, 0);
    float3 normal;
    surfacePointOf(random, counts.y, how.z != 0, position, normal, tinted);
    normal = turnNormal(source, normal);
    const float size = length(normal);
    if (how.y != 0 && size > 1e-20)
        turned = mul(standingOn(normal / size), turned);
#else
    const uint from = min(number * counts.z, counts.y - 1);
    if (how.z != 0) {
        const Point on = loadPoint(sourcePoints, from);
        position = on.position;
        tinted = on.color;
        there = on.size > 0.0;
        // Turned as it is about itself, before the node's own turn.
        turned = mul(turned, transpose(float3x3(
            turnBy(on.rotation, float3(1, 0, 0)) * on.size,
            turnBy(on.rotation, float3(0, 1, 0)) * on.size,
            turnBy(on.rotation, float3(0, 0, 1)) * on.size)));
    } else {
        position = asfloat(sourcePoints.Load3(from * 20));
        tinted = unpackColor(sourcePoints.Load(from * 20 + 12));
    }
#endif
    const float3 center = mul(source, float4(position, 1.0)).xyz;
    place = float4x4(float4(turned[0], center.x), float4(turned[1], center.y),
                     float4(turned[2], center.z), float4(0, 0, 0, 1));
    // Authored for the display, kept as light.
    if ((how.x & 1) != 0)
        color *= float4(pow(max(tinted.rgb, 0.0), 2.2), saturate(tinted.a));
#elif defined(PH_COPIES_ON_PARTICLES)
    const uint age = (number * counts.z + counts.y - window.z) % counts.y;
    const uint on = age * 64;
    there = age < window.w;
    const float4x4 stand = float4x4(asfloat(particles.Load4(on)), asfloat(particles.Load4(on + 16)),
                                    asfloat(particles.Load4(on + 32)), float4(0, 0, 0, 1));
    float3x3 turned = (float3x3)stand;
    const float size = length(float3(turned[0].x, turned[1].x, turned[2].x));
    // One that has died has none.
    there = there && size > 0.0;
    if (how.y == 0)
        turned = float3x3(size, 0, 0, 0, size, 0, 0, 0, size);
    // The node's own turn is the mesh's, before the particle's.
    turned = mul(turned, (float3x3)node);
    place = float4x4(float4(turned[0], stand[0].w), float4(turned[1], stand[1].w),
                     float4(turned[2], stand[2].w), float4(0, 0, 0, 1));
    if ((how.x & 1) != 0)
        color *= asfloat(particles.Load4(on + 48));
#endif
    // One that is not shown stays all zero, by which the draws know it.
#if defined(PH_COPIES_AGAIN)
    float4x4 placed = copy;
#else
    float4x4 placed = mul(place, copy);
#endif
    bool shown = there && (any(copy[0].xyz != 0.0) || any(copy[1].xyz != 0.0) ||
                           any(copy[2].xyz != 0.0));
    // Left as they are, to the bit, where there are none.
    if (shown && part.y > part.x) {
        Placed affected = placedOf(placed, color);
        shown = affect(affected, number, which, i);
        placed = matrixOf(affected);
        color = affected.color;
    }
    if ((how.x & 4) != 0)
        placed = mul(placed, own);
    placements.Store4(to, shown ? asuint(placed[0]) : uint4(0, 0, 0, 0));
    placements.Store4(to + 16, shown ? asuint(placed[1]) : uint4(0, 0, 0, 0));
    placements.Store4(to + 32, shown ? asuint(placed[2]) : uint4(0, 0, 0, 0));
    placements.Store4(to + 48, asuint(color));
}
