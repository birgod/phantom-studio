#ifndef PH_AREA_LIGHT_HLSLI
#define PH_AREA_LIGHT_HLSLI

// What arrives from a light that is a flat surface, a rectangle or a disk, and
// not a point. Both are a polygon here, whose light on a surface has a closed
// form: the integral along its edges (Lambert). What a glossy surface sends to
// the eye is the same integral after the matrix of area_light_table.hlsli.

#include "area_light_table.hlsli"

struct PhAreaShape
{
    float3 middle;   // from the point that is lit
    float3 across;   // to the middle of two of its sides
    float3 up;
    float3 facing;   // the way it shines
    bool round;
    bool bothWays;
};

// As many corners as a disk has. Few will do for a matt surface; a mirror shows
// them.
#define PH_AREA_CORNERS_MATT 8
#define PH_AREA_CORNERS_GLOSSY 20

// Corner `k` of `count`. A disk's lie as far out as gives the polygon its area.
float3 phAreaCorner(PhAreaShape shape, int k, int count)
{
    if (!shape.round)
    {
        const float2 side = float2(k == 1 || k == 2 ? 1.0 : -1.0, k >= 2 ? 1.0 : -1.0);
        return shape.middle + shape.across * side.x + shape.up * side.y;
    }
    const float turn = 6.28318530718 / count;
    float s, c;
    sincos(turn * (k + 0.5), s, c);
    const float far = sqrt(turn / sin(turn));
    return shape.middle + (shape.across * c + shape.up * s) * far;
}

// Seen from the side it shines to, 1 or -1 by which way round its corners go; 0
// where it does not shine.
float phAreaSide(PhAreaShape shape)
{
    const float ahead = -dot(shape.middle, shape.facing);
    if (ahead <= 1e-5 && !(shape.bothWays && ahead < -1e-5))
        return 0.0;
    return dot(cross(shape.across, shape.up), shape.middle) > 0.0 ? 1.0 : -1.0;
}

// The nearest place on it to `at`, a place on its plane; both from its middle.
float3 phAreaNearest(PhAreaShape shape, float3 at)
{
    float2 spot = float2(dot(at, shape.across) / dot(shape.across, shape.across),
                         dot(at, shape.up) / dot(shape.up, shape.up));
    spot = shape.round ? spot / max(length(spot), 1.0) : clamp(spot, -1.0, 1.0);
    return shape.across * spot.x + shape.up * spot.y;
}

// The angle between two directions, turned about the axis at right angles to
// them.
float3 phAreaEdge(float3 from, float3 to)
{
    const float3 axis = cross(from, to);
    const float sine = length(axis);
    return sine > 0.0 ? axis * (atan2(sine, dot(from, to)) / sine) : (float3)0.0;
}

// The light from all of it, had the surface no back: how much, along where it
// comes from on the whole. For a light of 1 from each of its points.
float3 phAreaFlux(PhAreaShape shape, float side)
{
    const int count = shape.round ? PH_AREA_CORNERS_MATT : 4;
    float3 sum = (float3)0.0;
    float3 from = phAreaCorner(shape, count - 1, count);
    for (int k = 0; k < count; ++k)
    {
        const float3 to = phAreaCorner(shape, k, count);
        sum += phAreaEdge(from, to);
        from = to;
    }
    return sum * (0.5 * side);
}

// A walk round a polygon that leaves out what of it is below z = 0, where it
// goes along the horizon instead. It is convex, so there is one such stretch.
struct PhAreaWalk
{
    float3 sum;
    float3 leaves;
    float3 returns;
    bool dips;
};

PhAreaWalk phAreaWalkStart()
{
    PhAreaWalk walk;
    walk.sum = (float3)0.0;
    walk.leaves = (float3)0.0;
    walk.returns = (float3)0.0;
    walk.dips = false;
    return walk;
}

// What of an edge is above; false when nothing is.
bool phAreaClip(inout PhAreaWalk walk, inout float3 from, inout float3 to)
{
    const bool starts = from.z > 0.0;
    const bool ends = to.z > 0.0;
    if (starts != ends)
    {
        float3 crossing = from + (to - from) * (from.z / (from.z - to.z));
        crossing.z = 0.0;
        walk.dips = true;
        if (starts)
            walk.leaves = to = crossing;
        else
            walk.returns = from = crossing;
    }
    return starts || ends;
}

void phAreaStep(inout PhAreaWalk walk, float3 from, float3 to)
{
    if (phAreaClip(walk, from, to))
        walk.sum += phAreaEdge(from, to);
}

// How much a cosine about z gets of it, and the way that comes from on the
// whole.
float phAreaWalkEnd(PhAreaWalk walk, float side, out float3 way)
{
    if (walk.dips)
        walk.sum += phAreaEdge(walk.leaves, walk.returns);
    way = walk.sum * side;
    return max(way.z * 0.5, 0.0);
}

// Where on a surface its light comes from.
struct PhAreaPlace
{
    float2 spot; // from its middle, 1 at its sides
    float blur;  // over how wide a part, 1 as wide as the surface
};

// That of the light that comes along `way`; none need be as long as 1.
PhAreaPlace phAreaPlaceOf(float3 middle, float3 across, float3 up, float3 way)
{
    PhAreaPlace place;
    place.spot = (float2)0.0;
    place.blur = 1.0;
    const float3 facing = cross(across, up);
    const float size = dot(facing, facing);
    const float ahead = dot(way, facing);
    if (size <= 0.0 || ahead == 0.0)
        return place;
    const float off = dot(middle, facing);
    const float3 at = way * (off / ahead) - middle;
    place.spot = clamp(float2(dot(cross(at, up), facing), dot(cross(across, at), facing)) / size,
                       -1.0, 1.0);
    // How far it is, of a square as large: what looks along `facing` from there
    // sees about as wide a part.
    place.blur = abs(off) * 0.5 * pow(size, -0.75);
    return place;
}

float3x3 phAreaFrame(float3 normal, float3 along)
{
    float3 x = along - normal * dot(along, normal);
    if (dot(x, x) < 1e-8)
        x = abs(normal.x) < 0.9 ? cross(normal, float3(1.0, 0.0, 0.0))
                                : cross(normal, float3(0.0, 1.0, 0.0));
    x = normalize(x);
    return float3x3(x, cross(normal, x), normal);
}

// What falls on a surface facing along `normal`, for a light of 1.
float phAreaOnto(PhAreaShape shape, float side, float3 normal)
{
    const float3x3 frame = phAreaFrame(normal, shape.across);
    const int count = shape.round ? PH_AREA_CORNERS_MATT : 4;
    PhAreaWalk walk = phAreaWalkStart();
    float3 from = mul(frame, phAreaCorner(shape, count - 1, count));
    for (int k = 0; k < count; ++k)
    {
        const float3 to = mul(frame, phAreaCorner(shape, k, count));
        phAreaStep(walk, from, to);
        from = to;
    }
    float3 way;
    return phAreaWalkEnd(walk, side, way);
}

// How a surface of some roughness, seen from some angle, mirrors a light.
struct PhAreaLobe
{
    float4 bend;  // m11, m22, m13
    float2 lean;  // cosine and sine
    // Undoes phAreaStretchedLobe's drawing out: a symmetrical matrix's xx, xy, yy.
    float3 stretch;
    float2 size;  // of all light, F0 * x + y
};

// Where in the tables an angle and a roughness are: the first of the row, and
// how far on to the next each way.
int phAreaCell(float angle, float roughness, out float2 part)
{
    const float2 at =
        float2(angle / acos(PH_AREA_LOWEST_COSINE) * (PH_AREA_ANGLES - 1),
               saturate((roughness - PH_AREA_LEAST_ROUGHNESS) /
                        (1.0 - PH_AREA_LEAST_ROUGHNESS)) *
                   (PH_AREA_ROUGHNESSES - 1));
    const int2 cell =
        min((int2)at, int2(PH_AREA_ANGLES - 2, PH_AREA_ROUGHNESSES - 2));
    part = at - cell;
    return cell.y * PH_AREA_ANGLES + cell.x;
}

// PhAreaLobe::size alone: also what is mirrored of light that is the same all
// round, whatever it comes from.
float2 phAreaSize(float NdotV, float roughness)
{
    float2 part;
    const int one = phAreaCell(acos(clamp(NdotV, PH_AREA_LOWEST_COSINE, 1.0)), roughness, part);
    const int two = one + PH_AREA_ANGLES;
    return lerp(lerp(kAreaSizes[one], kAreaSizes[one + 1], part.x),
                lerp(kAreaSizes[two], kAreaSizes[two + 1], part.x), part.y);
}

PhAreaLobe phAreaLobe(float NdotV, float roughness)
{
    const float angle = acos(clamp(NdotV, PH_AREA_LOWEST_COSINE, 1.0));
    float2 part;
    const int one = phAreaCell(angle, roughness, part);
    const int two = one + PH_AREA_ANGLES;
    const float4 bend = lerp(lerp(kAreaLobes[one], kAreaLobes[one + 1], part.x),
                             lerp(kAreaLobes[two], kAreaLobes[two + 1], part.x), part.y);

    PhAreaLobe lobe;
    lobe.size = lerp(lerp(kAreaSizes[one], kAreaSizes[one + 1], part.x),
                     lerp(kAreaSizes[two], kAreaSizes[two + 1], part.x), part.y);
    lobe.bend = float4(bend.xyz * (roughness * roughness), 0.0);
    lobe.stretch = float3(1.0, 0.0, 1.0);
    sincos(bend.w - angle, lobe.lean.y, lobe.lean.x);
    return lobe;
}

// Of a surface that is rougher along `along` than across it (the squares of its
// roughnesses). The lobe is wider by as much, one of the roughness between the
// two. Off by some hundredths of the peak away from it, and by more where it is
// seen at a slant of over 70 degrees.
PhAreaLobe phAreaStretchedLobe(float NdotV, float2 alpha, float3 normal,
                               float3 toEye, float3 along)
{
    const float middle = sqrt(alpha.x * alpha.y);
    PhAreaLobe lobe = phAreaLobe(NdotV, sqrt(middle));
    const float2 way = mul(phAreaFrame(normal, toEye), along).xy;
    const float2 less = middle / alpha;
    lobe.stretch = float3(way.x * way.x * less.x + way.y * way.y * less.y,
                          way.x * way.y * (less.x - less.y),
                          way.y * way.y * less.x + way.x * way.x * less.y);
    return lobe;
}

float3 phAreaBend(PhAreaLobe lobe, float3 at)
{
    const float z = lobe.lean.y * at.x + lobe.lean.x * at.z;
    const float2 spot = float2(
        (lobe.lean.x * at.x - lobe.lean.y * at.z - lobe.bend.z * z) / lobe.bend.x,
        at.y / lobe.bend.y);
    return float3(dot(lobe.stretch.xy, spot), dot(lobe.stretch.yz, spot), z);
}

// Which share of the lobe the light fills, and where on it that is.
float phAreaMirrored(PhAreaShape shape, float side, float3 normal, float3 toEye,
                     PhAreaLobe lobe, out PhAreaPlace place)
{
    const float3x3 frame = phAreaFrame(normal, toEye);
    const int count = shape.round ? PH_AREA_CORNERS_GLOSSY : 4;
    // Below the surface first, then behind the lobe.
    PhAreaWalk surface = phAreaWalkStart();
    PhAreaWalk walk = phAreaWalkStart();
    float3 from = mul(frame, phAreaCorner(shape, count - 1, count));
    for (int k = 0; k < count; ++k)
    {
        const float3 to = mul(frame, phAreaCorner(shape, k, count));
        float3 a = from;
        float3 b = to;
        if (phAreaClip(surface, a, b))
            phAreaStep(walk, phAreaBend(lobe, a), phAreaBend(lobe, b));
        from = to;
    }
    if (surface.dips)
        phAreaStep(walk, phAreaBend(lobe, surface.leaves),
                   phAreaBend(lobe, surface.returns));
    float3 way;
    const float much = phAreaWalkEnd(walk, side, way);
    place = phAreaPlaceOf(phAreaBend(lobe, mul(frame, shape.middle)),
                          phAreaBend(lobe, mul(frame, shape.across)),
                          phAreaBend(lobe, mul(frame, shape.up)), way);
    return saturate(much / 3.14159265359);
}

#endif // PH_AREA_LIGHT_HLSLI
