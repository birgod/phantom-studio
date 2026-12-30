// The particles of a system as bands that face the camera: with PH_BAND_TRAIL
// one behind each particle along the way it came, an instance each of two
// vertices a point; else a single one through all of them in the order they
// were born, a curve of kSteps quads from each to the next and a round end
// where there is no other to go to.

#include "particle_draw.hlsli"

struct Knot
{
    float3 position;
    float4 color;
    float size;
    float along; // the band, 0 to 1
};

#ifdef PH_BAND_TRAIL
// Where each was, by its slot: a ring of `band.x` points.
ByteAddressBuffer trails : register(THIRD_REG, space0);

float3 keptAt(uint slot, uint back)
{
    const uint kept = (band.y + band.x - min(back, band.x - 1)) % band.x;
    return mul(model, float4(asfloat(trails.Load3((slot * band.x + kept) * 12)), 1.0)).xyz;
}

// Where it was `seconds` before.
float3 before(Seen seen, uint slot, float seconds)
{
    if (seconds <= trail.y)
        return lerp(seen.position, keptAt(slot, 0),
                    trail.y > 0.0 ? seconds / trail.y : 0.0);
    const float x = (seconds - trail.y) / trail.z;
    const uint i = (uint)x;
    return lerp(keptAt(slot, i), keptAt(slot, i + 1), x - i);
}

float secondsAt(uint i)
{
    return i == 0 ? 0.0 : min(trail.y + (i - 1) * trail.z, trail.x);
}
#endif

#ifndef PH_BAND_TRAIL
static const uint kSteps = 8; // kRibbonSteps in PhParticleSystem.cpp

// False where there is none, or it has died.
bool aliveAt(int place, out Seen seen)
{
    seen = seenAt((uint)clamp(place, 0, (int)band.z - 1));
    return place >= 0 && place < (int)band.z && seen.age < seen.life;
}

// How far it is from `self` to the first on one side of it that is `reach`
// away, or to the last that is somewhere else: an emitter held for a few steps
// leaves several in one place, and those nearer than the band is wide shake.
// Neither says anything of the way the band goes.
float3 beside(uint self, int way, float3 position, float reach)
{
    float3 to = 0.0;
    for (int i = 1; i <= 8; ++i) {
        Seen other;
        if (!aliveAt((int)self + way * i, other))
            break;
        const float3 from = other.position - position;
        const float square = dot(from, from);
        if (square > 1e-10)
            to = from;
        if (square > reach * reach)
            break;
    }
    return to;
}

// The way the band goes at one of them, as the circle through it and those
// beside it does: the nearer one says more. Less than one where it turns back.
float3 wayAt(uint self, Seen seen)
{
    const float reach = 0.5 * seen.size;
    const float3 came = -beside(self, -1, seen.position, reach);
    const float3 goes = beside(self, 1, seen.position, reach);
    const float a = length(came), b = length(goes);
    if (a <= 0.0 || b <= 0.0)
        return a + b > 0.0 ? (came + goes) / (a + b) : 0.0;
    return (came / a * b + goes / b * a) / (a + b);
}
#endif

#ifdef PH_BAND_TRAIL
Output main(uint vertexId : SV_VertexID, uint place : SV_InstanceID)
#else
Output main(uint vertexId : SV_VertexID)
#endif
{
    Knot knot;
    float3 way; // the band goes there
    float beyond = 0.0; // the band's end, 1 at the tip of what rounds it
#ifdef PH_BAND_TRAIL
    const Seen seen = seenAt(place);
    // All of its vertices or none: they share triangles.
    if (seen.age >= seen.life + trail.x)
        return nothing();
    const float across = (vertexId & 1) ? 1.0 : -1.0;
    const uint slot = (range.x + place) % range.y;
    const uint i = vertexId / 2;
    const float seconds = secondsAt(i);
    knot.position = before(seen, slot, seconds);
    way = before(seen, slot, secondsAt(i + 1)) -
        (i > 0 ? before(seen, slot, secondsAt(i - 1)) : knot.position);
    knot.along = seconds / trail.x;
    knot.color = seen.color;
    knot.color.a *= 1.0 - knot.along;
    knot.size = seen.size * trail.w * (1.0 - knot.along);
#else
    const float2 corner = kCorners[vertexId % 6];
    const float across = corner.x;
    const uint piece = vertexId / 6 % (kSteps + 2);
    const uint self = vertexId / (6 * (kSteps + 2));
    const Seen from = seenAt(self);
    const Seen to = seenAt(self + 1);
    if (from.age >= from.life || to.age >= to.life)
        return nothing();
    float t = (piece + (corner.y < 0.0 ? 1.0 : 0.0)) / kSteps;
    if (piece >= kSteps) {
        t = piece == kSteps ? 0.0 : 1.0;
        // A picture is not drawn past its edge.
        Seen beside;
        if (sheet.z > 0.5 || aliveAt(t < 0.5 ? (int)self - 1 : (int)self + 2, beside))
            return nothing();
        beyond = corner.y < 0.0 ? 1.0 : 0.0;
    }
    const float3 chord = to.position - from.position;
    const float3 left = wayAt(self, from), right = wayAt(self + 1, to);
    const float3 leaves = left * length(chord), comes = right * length(chord);
    const float s = 1.0 - t;
    knot.position = from.position * (s * s * (1.0 + 2.0 * t)) + leaves * (s * s * t) +
                    to.position * (t * t * (3.0 - 2.0 * t)) - comes * (t * t * s);
    // At its ends as the one there says: the two may be in one place.
    way = t <= 0.0 ? left
        : t >= 1.0 ? right
                   : chord * (6.0 * s * t) + leaves * (s * (1.0 - 3.0 * t)) +
                         comes * (t * (3.0 * t - 2.0));
    knot.color = lerp(from.color, to.color, t);
    knot.size = lerp(from.size, to.size, t);
    knot.along = lerp(from.u, to.u, t);
#endif

    // One thinner than two pixels would come and go between the samples, being
    // fainter towards its edges: that width, and as much fainter.
    const float least = 2.0 * up.w * abs(mul(viewProjection, float4(knot.position, 1.0)).w);
    if (knot.size < least) {
        knot.color.a *= knot.size / least;
        knot.size = least;
    }
    // Square to the way both its quads go, so that they meet.
    const float3 side = cross(way, sightOf(knot.position));
    const float reach = length(side);
    const float3 aside = reach > 1e-12 ? side / reach : 0.0;
    float3 world = knot.position + aside * (across * 0.5 * knot.size);
    // It is round across, and at its ends.
    float2 rim = float2(across, 0.0);
    const float3 onward = dot(way, way) > 0.0 ? normalize(way) : 0.0;
#ifndef PH_BAND_TRAIL
    if (beyond > 0.0) {
        rim.y = t < 0.5 ? -1.0 : 1.0;
        world += onward * (rim.y * 0.5 * knot.size);
    }
#endif
    // Without a picture, the middle of the soft disc from edge to edge, and
    // half of one at its ends.
    return placed(world,
                  float2(across * 0.5 + 0.5,
                         sheet.z > 0.5 ? knot.along : 0.5 + 0.5 * beyond),
                  knot.color,
#ifdef PH_BAND_TRAIL
                  seen.number * 2 + 1,
#else
                  vertexId / 6,
#endif
                  knot.position, knot.size, rim, aside, onward);
}
