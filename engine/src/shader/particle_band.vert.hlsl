// The particles of a system as bands that face the camera: with PH_BAND_TRAIL
// one behind each particle along the way it came, an instance each of two
// vertices a point; else a single one through all of them in the order they
// were born, a quad of six vertices from each to the next.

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
ByteAddressBuffer trails : register(t2, space0);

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
// The first on one side of `self` that is somewhere else, or `position` at the
// band's end: an emitter held for a few steps leaves several in one place,
// which say nothing of the way the band goes.
float3 beside(uint self, int way, float3 position)
{
    for (int i = 1; i <= 8; ++i) {
        const int at = (int)self + way * i;
        if (at < 0 || at >= (int)band.z)
            break;
        const Seen other = seenAt((uint)at);
        if (other.age >= other.life)
            break;
        const float3 from = other.position - position;
        if (dot(from, from) > 1e-10)
            return other.position;
    }
    return position;
}
#endif

#ifdef PH_BAND_TRAIL
Output main(uint vertexId : SV_VertexID, uint place : SV_InstanceID)
#else
Output main(uint vertexId : SV_VertexID)
#endif
{
    Knot knot;
    float3 last, next; // the points on either side of it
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
    last = i > 0 ? before(seen, slot, secondsAt(i - 1)) : knot.position;
    next = before(seen, slot, secondsAt(i + 1));
    knot.along = seconds / trail.x;
    knot.color = seen.color;
    knot.color.a *= 1.0 - knot.along;
    knot.size = seen.size * trail.w * (1.0 - knot.along);
#else
    const float across = kCorners[vertexId % 6].x;
    const uint quad = vertexId / 6;
    const Seen from = seenAt(quad);
    const Seen to = seenAt(quad + 1);
    if (from.age >= from.life || to.age >= to.life)
        return nothing();
    const uint self = quad + (kCorners[vertexId % 6].y < 0.0 ? 1 : 0);
    Seen seen = from;
    if (self != quad)
        seen = to;
    last = beside(self, -1, seen.position);
    next = beside(self, 1, seen.position);
    knot.position = seen.position;
    knot.color = seen.color;
    knot.size = seen.size;
    knot.along = seen.u;
#endif

    // One thinner than two pixels would come and go between the samples, being
    // fainter towards its edges: that width, and as much fainter.
    const float least = 2.0 * up.w * abs(mul(viewProjection, float4(knot.position, 1.0)).w);
    if (knot.size < least) {
        knot.color.a *= knot.size / least;
        knot.size = least;
    }
    // Square to the way both its quads go, so that they meet.
    const float3 side = cross(next - last, sightOf(knot.position));
    const float reach = length(side);
    const float3 world = knot.position +
        (reach > 1e-12 ? side / reach : 0.0) * (across * 0.5 * knot.size);
    // Without a picture, the middle of the soft disc from edge to edge.
    return placed(world, float2(across * 0.5 + 0.5, sheet.z > 0.5 ? knot.along : 0.5),
                  knot.color);
}
