// The strands of a fur (PhFur), worked out once for all that draw them.
//
//   PH_FUR_SWING  the guides go on for a frame, in steps
//   PH_FUR_PLACE  each strand, by the guides about it, with its clump and curls
//
// All of it in the world.

#include "fur.hlsli"
#include "particle_hash.hlsli"

cbuffer FurBlock : register(b0, space2)
{
    float4x4 model;   // from the mesh to the world
    uint4 counts;     // x: strands or guides, y: points of a strand, z: the
                      // vertices are packed, w: what there is, a bit each: 1
                      // the guides swing, 2 they are as long as they say, 4 a
                      // map of lengths, 8 one of colours, 16 that is linear
    float4 lengths;   // x: metres, y: how much shorter one may be, of 1, z: how
                      // high the fur stands for each metre of length
    float4 clumps;    // x: how much at the tip, y: towards the tip alone, z:
                      // how much shorter a clump's outer strands are
    float4 curls;     // x: metres, y: turns, z: how much each has of its own,
                      // w: frizz, in metres
    float4 rootColor; // rgb, w: how much lighter or darker each may be
    float4 tipColor;
    // Of the swinging.
    float4 gravity; // xyz, w: seconds of a step
    float4 swings;  // x: how hard it is drawn back at the skin, a second
                    // squared, y: and at the tip, z: how much of its speed is
                    // left after a step, w: how thick it is to what it touches
    uint4 steps;    // x: how many, y: colliders, z: forces, w: 1 begins anew
    float4 moment;  // x: seconds, at the end, y: how many a frame has in one
};

ByteAddressBuffer roots : register(
#ifdef PH_FUR_SWING
    t0
#else
    t2
#endif
    , space0);
ByteAddressBuffer sourceVertices : register(
#ifdef PH_FUR_SWING
    t1
#else
    t3
#endif
    , space0);
ByteAddressBuffer shapes : register(
#ifdef PH_FUR_SWING
    t2
#else
    t4
#endif
    , space0);

#define PH_VERTICES_OF_MESH
#include "surface_points.hlsli"

// PhFurRoots::Root
struct Root
{
    uint3 corners;
    float2 shares;
    float2 way;
    float number;
    float2 texCoord;
    uint clump;
    float length;
    uint3 guides;
    uint guideShares;
};

Root rootAt(ByteAddressBuffer from, uint i)
{
    const uint4 a = from.Load4(i * 64), b = from.Load4(i * 64 + 16),
                c = from.Load4(i * 64 + 32), d = from.Load4(i * 64 + 48);
    Root root;
    root.corners = a.xyz;
    root.shares = asfloat(uint2(a.w, b.x));
    root.way = asfloat(b.yz);
    root.number = asfloat(b.w);
    root.texCoord = asfloat(c.xy);
    root.clump = c.z;
    root.length = asfloat(c.w);
    root.guides = d.xyz;
    root.guideShares = d.w;
    return root;
}

// Where one grows, as the mesh is bent now.
struct Place
{
    float3 at;
    float3 along; // the way it lies
    float3 up;
    float3 across;
};

Place placeOf(Root root)
{
    const bool isPacked = counts.z != 0;
    const MeshVertex a = meshVertexAt(root.corners.x, isPacked);
    const MeshVertex b = meshVertexAt(root.corners.y, isPacked);
    const MeshVertex c = meshVertexAt(root.corners.z, isPacked);
    const float3 shares = float3(1.0 - root.shares.x - root.shares.y, root.shares);
    Place place;
    place.at = mul(model, float4(a.position * shares.x + b.position * shares.y +
                                     c.position * shares.z, 1.0)).xyz;
    const float3 ab = mul((float3x3)model, b.position - a.position);
    const float3 ac = mul((float3x3)model, c.position - a.position);
    float3 up = a.normal * shares.x + b.normal * shares.y + c.normal * shares.z;
    if (dot(up, up) < 1e-12)
        up = cross(b.position - a.position, c.position - a.position);
    up = turnNormal(model, up);
    place.up = up / max(length(up), 1e-20);
    float3 along = ab * root.way.x + ac * root.way.y;
    along -= place.up * dot(along, place.up);
    const float much = length(along);
    place.along = much > 1e-12 ? along / much
                               : normalize(cross(place.up, float3(0.577, -0.577, 0.577)));
    place.across = cross(place.along, place.up);
    return place;
}

float3 turned(Place place, float3 by)
{
    return place.along * by.x + place.up * by.y + place.across * by.z;
}

float lengthOfGuide(Root guide)
{
    return (counts.w & 2) != 0 ? guide.length * lengths.x : lengths.x;
}

#ifdef PH_FUR_SWING

ByteAddressBuffer colliders : register(t3, space0);
ByteAddressBuffer forces : register(t4, space0);
ByteAddressBuffer fields : register(t5, space0);
// Of each guide its knots, where they are and how fast they go, 32 bytes each;
// then, along, up and across, the way down was when it began, and its length.
RWByteAddressBuffer guides : register(u0, space1);
// And how far from where they would lie, of a length of 1.
RWByteAddressBuffer sways : register(u1, space1);

#include "gradient_noise.hlsli"
#include "particle_forces.hlsli"
#include "particle_collide.hlsli"

static const uint kGuideBytes = 32 * 8 + 16;

// Out of what is in the way.
float3 pressed(float3 at, float radius, float part)
{
    for (uint i = 0; i < steps.y; ++i) {
        const uint entry = i * 208;
        const float3x4 before = rowsAt(entry);
        const float3x4 to = before + (rowsAt(entry + 48) - before) * part;
        const float4 shape = asfloat(colliders.Load4(entry + 192));
        float least;
        const float3 p = mul(to, float4(at, 1.0));
        const float4 out_ = outOf((uint)shape.w, shape.xyz, p, least);
        if (out_.w >= radius)
            continue;
        const float3x4 backBefore = rowsAt(entry + 96);
        const float3x4 back = backBefore + (rowsAt(entry + 144) - backBefore) * part;
        at += mul((float3x3)back, out_.xyz * (radius - out_.w));
    }
    return at;
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i >= counts.x)
        return;
    const Root root = rootAt(roots, i);
    const Place place = placeOf(root);
    const float whole = lengthOfGuide(root);
    const float piece = whole / (kKnots - 1);
    const uint mine = i * kGuideBytes;

    float3 lies[kKnots]; // from the root
    float3 at[kKnots], speed[kKnots];
    uint k;
    for (k = 0; k < kKnots; ++k) {
        lies[k] = turned(place, asfloat(shapes.Load3((i * kKnots + k) * 16))) * whole;
        at[k] = asfloat(guides.Load3(mine + k * 32));
        speed[k] = asfloat(guides.Load3(mine + k * 32 + 16));
    }
    const float3 rootBefore = at[0];
    float3 rest = asfloat(guides.Load3(mine + 256));
    // As it lay when it began is how it was combed, its weight and all: what
    // pulls at it is only how much another way down is now.
    if (steps.w != 0 || !all(abs(rootBefore) < 1e6) ||
        length(place.at - rootBefore) > max(1.0, 5.0 * whole)) {
        for (k = 0; k < kKnots; ++k) {
            at[k] = place.at + lies[k];
            speed[k] = 0;
        }
        rest = float3(dot(gravity.xyz, place.along), dot(gravity.xyz, place.up),
                      dot(gravity.xyz, place.across));
    } else {
        const float3 down = gravity.xyz - turned(place, rest);
        const float step = gravity.w;
        for (uint turn = 0; turn < steps.x; ++turn) {
            const float part = (turn + 1.0) / steps.x;
            const float3 now = lerp(rootBefore, place.at, part);
            float3 to[kKnots];
            to[0] = now;
            for (k = 1; k < kKnots; ++k) {
                const Pull pull = pullAt(at[k], steps.z, part, moment.y,
                                         moment.x - (steps.x - turn - 1.0) * step);
                // What takes it along does so the better the faster it is, and
                // no faster than itself.
                speed[k] = (speed[k] * swings.z + (down + pull.push + pull.blow) * step) /
                           (1.0 + pull.grip * step);
                const float3 free = at[k] + speed[k] * step;
                // Drawn to where it lies, however hard without going past it.
                const float hard = lerp(swings.x, swings.y, (k - 1.0) / (kKnots - 2)) *
                                   step * step;
                to[k] = lerp(free, now + lies[k], hard / (1.0 + hard));
            }
            float3 drawn[kKnots]; // by the one after it
            for (k = 0; k < kKnots; ++k)
                drawn[k] = 0;
            for (uint round = 0; round < 2; ++round) {
                for (k = 1; k < kKnots; ++k) {
                    const float3 way = to[k] - to[k - 1];
                    const float far = length(way);
                    const float3 kept =
                        to[k - 1] + (far > 1e-9 ? way * (piece / far) : lies[k] - lies[k - 1]);
                    drawn[k] += kept - to[k];
                    to[k] = kept;
                }
                if (round == 1)
                    break;
                for (k = 1; k < kKnots; ++k) {
                    to[k] = pressed(to[k], swings.w, part);
                    // Nor into the skin, which falls away beside where it grows,
                    // as a ball of ten centimetres does.
                    const float3 off = to[k] - now;
                    const float high = dot(off, place.up);
                    const float beside = dot(off, off) - high * high;
                    const float combed = dot(lies[k], place.up);
                    const float least =
                        min(combed, min(0.1 * combed, 0.25 * piece) - beside / 0.2);
                    if (high < least)
                        to[k] += place.up * (least - high);
                }
            }
            for (k = 1; k < kKnots; ++k) {
                // Each holds the one before it back as much as it is held
                // (Müller et al. 2012): without that the tip is heavier.
                const float3 back = k + 1 < kKnots ? -0.9 * drawn[k + 1] : 0.0;
                speed[k] = (to[k] - at[k] + back) / step;
                // Nothing of a strand goes faster than this.
                speed[k] *= min(1.0, 50.0 / max(length(speed[k]), 1e-6));
                at[k] = to[k];
            }
            speed[0] = 0;
            at[0] = now;
        }
    }
    for (k = 0; k < kKnots; ++k) {
        guides.Store4(mine + k * 32, asuint(float4(at[k], 0.0)));
        guides.Store4(mine + k * 32 + 16, asuint(float4(speed[k], 0.0)));
        sways.Store4((i * kKnots + k) * 16,
                     asuint(float4((at[k] - place.at - lies[k]) / max(whole, 1e-9), 0.0)));
    }
    guides.Store4(mine + 256, asuint(float4(rest, whole)));
}

#endif // PH_FUR_SWING

#ifdef PH_FUR_PLACE

Texture2D lengthMap : register(t0, space0);
SamplerState lengthSmp : register(s0, space0);
Texture2D colorMap : register(t1, space0);
SamplerState colorSmp : register(s1, space0);
ByteAddressBuffer guideRoots : register(t5, space0);
ByteAddressBuffer sways : register(t6, space0);
RWByteAddressBuffer points : register(u0, space1);
RWByteAddressBuffer strands : register(u1, space1);

// How long one is, 0 for none, and how long its guides are there.
float lengthOf(Root root, out float full)
{
    float whole = lengths.x;
    if ((counts.w & 2) != 0) {
        const float2 shares = float2(root.guideShares & 0xffff, root.guideShares >> 16) / 65535.0;
        const float3 each = float3(shares, max(1.0 - shares.x - shares.y, 0.0));
        float far = 0.0;
        for (int g = 0; g < 3; ++g)
            far += each[g] * rootAt(guideRoots, root.guides[g]).length;
        whole *= far;
    }
    full = whole;
    if ((counts.w & 4) != 0) {
        const float much = lengthMap.SampleLevel(lengthSmp, root.texCoord, 0.0).r;
        whole *= much > 0.02 ? much : 0.0;
    }
    return whole * (1.0 - lengths.y * frac(root.number * 61.803));
}

// Its knots, by the guides about it.
// One that is shorter than they are ends sooner.
void knotsOf(Root root, Place place, float whole, float full, out float3 knots[kKnots])
{
    const float share = saturate(whole / max(full, 1e-9));
    const float2 shares = float2(root.guideShares & 0xffff, root.guideShares >> 16) / 65535.0;
    const float3 each = float3(shares, max(1.0 - shares.x - shares.y, 0.0));
    const bool swings_ = (counts.w & 1) != 0;
    knots[0] = place.at;
    float3 last = 0;
    for (uint k = 1; k < kKnots; ++k) {
        const uint from = min((uint)(k * share), kKnots - 2);
        const float part = k * share - from;
        float3 by = 0, sway = 0;
        for (int g = 0; g < 3; ++g) {
            const uint at = (root.guides[g] * kKnots + from) * 16;
            by += each[g] * lerp(asfloat(shapes.Load3(at)), asfloat(shapes.Load3(at + 16)), part);
            if (swings_)
                sway += each[g] *
                        lerp(asfloat(sways.Load3(at)), asfloat(sways.Load3(at + 16)), part);
        }
        const float3 to = turned(place, by) + sway;
        // As long as it is however the guides come together.
        const float3 way = to - last;
        const float far = length(way);
        knots[k] = knots[k - 1] +
                   (far > 1e-9 ? way / far : place.up) * (whole / (kKnots - 1));
        last = to;
    }
}

// Between them, as smooth as the curve through them is.
float3 between(float3 knots[kKnots], float along, out float3 way)
{
    const float at = along * (kKnots - 1);
    const int i = min((int)at, (int)kKnots - 2);
    const float t = at - i;
    const float3 b = knots[i], c = knots[i + 1];
    const float3 a = i > 0 ? knots[i - 1] : 2.0 * b - c;
    const float3 d = i + 2 < (int)kKnots ? knots[i + 2] : 2.0 * c - b;
    const float3 p = 0.5 * (c - a), q = a - 2.5 * b + 2.0 * c - 0.5 * d,
                 r = 1.5 * (b - c) + 0.5 * (d - a);
    way = p + t * (2.0 * q + 3.0 * t * r);
    return b + t * (p + t * (q + t * r));
}

uint packed(float4 color)
{
    const uint4 bytes = (uint4)(saturate(color) * 255.0 + 0.5);
    return bytes.x | (bytes.y << 8) | (bytes.z << 16) | (bytes.w << 24);
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    // More of them than a group counts to in one way.
    const uint i = id.x + id.y * 64 * 1024;
    if (i >= counts.x)
        return;
    const Root root = rootAt(roots, i);
    const Place place = placeOf(root);
    float full;
    const float whole = lengthOf(root, full);
    const uint count = counts.y;

    float4 tint = 1.0;
    if ((counts.w & 8) != 0) {
        tint = colorMap.SampleLevel(colorSmp, root.texCoord, 0.0);
        if ((counts.w & 16) != 0)
            tint.rgb = pow(saturate(tint.rgb), 1.0 / 2.2);
    }
    const float shade = 1.0 + rootColor.w * (2.0 * frac(root.number * 127.1 + 0.37) - 1.0);

    float3 knots[kKnots], middle[kKnots];
    float3 from = 0;
    knotsOf(root, place, whole, full, knots);
    const bool isClumped = clumps.x > 0.0 && root.clump != i;
    float round = frac(root.number * 11.7);
    float pulled = 0.0;
    if (clumps.x > 0.0) {
        const Root other = rootAt(roots, root.clump);
        round = lerp(frac(other.number * 11.7), round, curls.z);
        if (isClumped) {
            const Place there = placeOf(other);
            from = place.at - there.at;
            knotsOf(other, there, whole, full, middle);
            pulled = clumps.x;
        }
    }

    float3 way;
    for (uint j = 0; j < count; ++j) {
        const float along = j / (count - 1.0);
        float3 at = between(knots, along, way);
        if (pulled > 0.0) {
            float3 unused;
            const float much = pulled * pow(along, clumps.y);
            at = lerp(at, between(middle, along, unused), much);
        }
        way /= max(length(way), 1e-12);
        const float3 side = normalize(cross(way, place.across) + 1e-6 * place.up);
        const float3 other = cross(way, side);
        // Curls and frizz begin at the skin with nothing.
        const float grown = 1.0 - exp(-6.0 * along);
        if (curls.x > 0.0) {
            const float angle = 6.2831853 * (curls.y * along + round);
            const float2 begin = float2(cos(6.2831853 * round), sin(6.2831853 * round));
            const float2 circle = float2(cos(angle), sin(angle)) - begin * (1.0 - grown);
            at += (side * circle.x + other * circle.y) * (curls.x * grown);
        }
        if (curls.w > 0.0) {
            const float3 phase = 6.2831853 * frac(root.number * float3(17.3, 31.7, 53.9));
            const float2 wave =
                float2(sin(7.0 * along + phase.x) + 0.6 * sin(17.0 * along + phase.y),
                       sin(8.5 * along + phase.z) + 0.6 * sin(14.0 * along + phase.x));
            at += (side * wave.x + other * wave.y) * (0.6 * curls.w * grown * along);
        }
        const float high = dot(at - place.at, place.up) / max(whole * lengths.z, 1e-9);
        points.Store4((i * count + j) * 16, asuint(float4(at, saturate(high))));
    }
    strands.Store4(i * 32, asuint(float4(place.up, whole)));
    strands.Store4(i * 32 + 16,
                   uint4(packed(float4(tint.rgb * shade * 0.5, tint.a)),
                         asuint(root.number), 0, 0));
}

#endif // PH_FUR_PLACE
