#ifndef PH_POINT_CODE_HLSLI
#define PH_POINT_CODE_HLSLI

// What is around the code of a point (PhPointSource): the points that come in
// and go out, and what the code can use without asking for it. The layout is
// PhPointProgram's.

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
