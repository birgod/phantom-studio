#ifndef PH_POINT_CODE_HLSLI
#define PH_POINT_CODE_HLSLI

// What is around the code of a point (PhPointSource): the points that come in
// and go out, and what the code can use without asking for it. The layout is
// PhPointProgram's.

#ifdef PH_POINT_NEARBY
#ifdef PH_POINT_PREVIOUS
#define PH_GRID_POINTS t2
#define PH_GRID_PLACES t3
#else
#define PH_GRID_POINTS t1
#define PH_GRID_PLACES t2
#endif
#include "point_grid.hlsli"
#endif
#include "particle_hash.hlsli"
#include "gradient_noise.hlsli"
#include "points.hlsli"

ByteAddressBuffer phIncoming : register(t0, space0);
#ifdef PH_POINT_PREVIOUS
ByteAddressBuffer phPrevious : register(t1, space0);
#endif
RWByteAddressBuffer phMade : register(u0, space1);

cbuffer PhPointParams : register(b0, space2)
{
    uint4 phStep;
    uint4 phGiven;
    float4 phTimes;
    uint4 phValues[16];
};

static uint index;      // which point this is
static uint count;      // how many there are
static uint frame;      // steps since the start: 0 is the first
static float time;      // seconds since the start
static float deltaTime; // seconds since the step before
#ifdef PH_POINT_NEARBY
static float nearbyReach; // how far off one can be found at all
#endif

bool phHas(uint value) { return ((phStep.z >> value) & 1) != 0; }

// Another point as it comes in. One past the last is not shown.
Point incoming(uint i)
{
    // None came in: they begin here.
    if (phGiven.x == 0) {
        Point p = newPoint();
        p.size = i < phStep.x ? 1.0 : 0.0;
        return p;
    }
    Point p = loadPoint(phIncoming, min(i, phGiven.x - 1));
    if (i >= phGiven.x)
        p.size = 0.0;
    return p;
}
Point incoming() { return incoming(index); }

#ifdef PH_POINT_PREVIOUS
// A point as this code left it in the step before; as it comes in when there
// is none, as in the first step.
Point previous(uint i)
{
    if (i < phGiven.y)
        return loadPoint(phPrevious, i);
    return incoming(i);
}
Point previous() { return previous(index); }
#endif

#ifdef PH_POINT_NEARBY
uint phOwn() { return index; }

// The others near a place, one after the other, in no order to speak of:
//
//   Nearby other = nearby();
//   while (other.next())
//       push += other.away;
//
// They are as the step before left them in code that uses previous(), else as
// they come in, and only those that are shown.
struct Nearby
{
    uint index; // for previous() and incoming()
    float3 position;
    float3 velocity;
    float3 away; // from it to the place
    float distance;
    // How many it stands for: 1, but in a crowd only some are looked at.
    float weight;

    float3 phFrom;
    float phRadius;
    uint phWhich, phAt;
    Cube phCube;

    bool next()
    {
        // Once round for each that is looked at, and for each cube.
        for (uint i = 0; i < 27 * (kMostLookedAt + 1); ++i) {
            if (phAt >= phCube.count) {
                if (phWhich >= 27)
                    return false;
                phCube = cubeRound(cubeOf(phFrom, phTimes.z), phWhich++, phStep.w);
                phAt = 0;
                continue;
            }
            Neighbour found;
            uint at;
            if (!neighbourIn(phCube, phAt++, phTimes.z, found, at) ||
                found.number == kNobody || found.number == phOwn())
                continue;
            const float3 off = phFrom - found.position;
            const float far = length(off);
            if (!(far < phRadius))
                continue;
            index = found.number;
            position = found.position;
            velocity = velocityOfNeighbour(at);
            away = off;
            distance = far;
            weight = phCube.each;
            return true;
        }
        return false;
    }
};

// Those within `radius` of a place, nearbyReach at the most; never this point
// itself.
Nearby nearby(float3 place, float radius)
{
    Nearby other = (Nearby)0;
    other.phFrom = place;
    other.phRadius = min(radius, nearbyReach);
    // None at all where there is nothing to look through.
    other.phWhich = phStep.w != 0 && isNumber(place) ? 0 : 27;
    return other;
}
Nearby nearby(float3 place) { return nearby(place, nearbyReach); }
// Of this point, where it was with the others.
Nearby nearby()
{
#ifdef PH_POINT_PREVIOUS
    return nearby(previous(index).position);
#else
    return nearby(incoming(index).position);
#endif
}
#endif

// 0 up to 1, never at 1: of each point another, and always the same. Another
// `n` is another number.
float random(uint n)
{
    Random drawn = randomOf(index, n, 7);
    return next(drawn);
}
float random() { return random(0); }

// Smooth noise in space, about -1 to 1, and as a flow that goes round without
// ever bunching up.
float noise(float3 p) { return noiseAt(p).w; }
float3 swirl(float3 p) { return curl(p, 0.0); }

// A rotation by an angle in radians about an axis of any length.
float4 turnAbout(float3 axis, float angle)
{
    const float size = length(axis);
    if (size < 1e-20)
        return float4(0, 0, 0, 1);
    return float4(axis / size * sin(angle * 0.5), cos(angle * 0.5));
}

#endif // PH_POINT_CODE_HLSLI
