// What particles run into (PhParticleSystem::Collider), and what comes of it.
// The one that includes this declares `colliders`, 208 bytes each: from the
// space the particles move in to the shape's own frame, where a metre is a
// metre, at the frame's start and at its end, the two ways back, three rows
// each; then the shape's size and its kind. It declares `fields`, too
// (distance_field.hlsli, height_field.hlsli).

#include "distance_field.hlsli"
#include "height_field.hlsli"

// Nearer than this, in metres, is touching.
static const float kTouch = 1e-4;
// Going into it by less than this in what is left of a step is going along it:
// what rests on something would otherwise hit it over and over.
static const float kInto = 1e-5;
// Parts of the way that are looked at at least: what is only grazed for less
// than one of them may be missed.
static const int kLooks = 16;

float3x4 rowsAt(uint at)
{
    return float3x4(asfloat(colliders.Load4(at)), asfloat(colliders.Load4(at + 16)),
                    asfloat(colliders.Load4(at + 32)));
}

// Between two that may be the same: then exactly that one, which lerp() need
// not give.
float3 along(float3 from, float3 to, float part)
{
    // As written: put together another way it is off by a rounding.
    precise const float3 at = from + (to - from) * part;
    return at;
}

// As outOf(), of a shape that is worked out.
float4 outOfShape(uint kind, float3 size, float3 p)
{
    if (kind == 0) // Plane
        return float4(0, 1, 0, p.y);
    if (kind == 1) { // Box
        const float3 q = abs(p) - size;
        const float3 beyond = max(q, 0.0);
        const float away = length(beyond);
        const float3 side = float3(p.x < 0.0 ? -1 : 1, p.y < 0.0 ? -1 : 1, p.z < 0.0 ? -1 : 1);
        if (away > 0.0)
            return float4(side * beyond / away, away);
        if (q.x >= q.y && q.x >= q.z)
            return float4(side.x, 0, 0, q.x);
        return q.y >= q.z ? float4(0, side.y, 0, q.y) : float4(0, 0, side.z, q.z);
    }
    if (kind == 2) { // Capsule: x is the radius, y half of what is between the ends
        p.y -= clamp(p.y, -size.y, size.y);
        const float r = length(p);
        return float4(r > 0.0 ? p / r : float3(1, 0, 0), r - size.x);
    }
    if (kind == 3) { // Cylinder: x is the radius, y half the height
        const float r = length(p.xz);
        const float2 round = r > 0.0 ? p.xz / r : float2(1, 0);
        const float2 q = float2(r, abs(p.y)) - size.xy;
        const float2 beyond = max(q, 0.0);
        const float away = length(beyond);
        const float2 way = away > 0.0 ? beyond / away : q.x > q.y ? float2(1, 0) : float2(0, 1);
        return float4(round.x * way.x, p.y < 0.0 ? -way.y : way.y, round.y * way.x,
                      away > 0.0 ? away : max(q.x, q.y));
    }
    // Ellipsoid, near enough: exact on its surface.
    const float3 a = p / size;
    const float3 b = a / size;
    const float k = length(a), slope = length(b);
    if (slope <= 0.0)
        return float4(0, 1, 0, -min(size.x, min(size.y, size.z)));
    return float4(b / slope, k * (k - 1.0) / slope);
}

// xyz: the way out of a shape at `p`; w: how far out it is, below 0 inside.
// `least`: no nearer than that, where w is only near enough.
float4 outOf(uint kind, float3 size, float3 p, out float least)
{
    if (kind == 5) { // Field: x is where it begins
        const FieldPlace place = fieldAt(size.x, p);
        least = place.least;
        return float4(place.way, place.away);
    }
    if (kind == 6) // Heights: as a Field
        return outOfHeights(size.x, p, least);
    const float4 surface = outOfShape(kind, size, p);
    least = surface.w;
    return surface;
}

struct Contact
{
    float when;    // of the way; above 1 for none
    float3 at;     // on the surface, in the shape's frame
    float3 normal;
};

// The first a ball of `radius` on its way from `a` to `b` touches of a shape.
Contact contactOf(uint kind, float3 size, float radius, float3 a, float3 b)
{
    Contact contact;
    contact.when = 2.0;
    contact.at = 0;
    contact.normal = 0;
    const float3 way = b - a;
    const float far = length(way);
    float when = 0.0, before = 0.0;
    for (int i = 0; i <= kLooks + 1; ++i) {
        float least;
        float4 surface = outOf(kind, size, a + way * when, least);
        float gap = surface.w - radius;
        // One already inside comes out, whichever way it goes.
        if (gap < -kTouch || (gap <= kTouch && dot(surface.xyz, way) < -kInto)) {
            // Past the middle of something thin the way out is the far side's:
            // back to where it went in.
            if (i > 0) {
                for (int halving = 0; halving < 10; ++halving) {
                    const float middle = 0.5 * (before + when);
                    float unused;
                    if (outOf(kind, size, a + way * middle, unused).w > radius)
                        before = middle;
                    else
                        when = middle;
                }
                surface = outOf(kind, size, a + way * when, least);
                gap = surface.w - radius;
            }
            contact.when = when;
            contact.at = a + way * when - surface.xyz * gap;
            contact.normal = surface.xyz;
            return contact;
        }
        const float sure = least - radius;
        if (when >= 1.0 || sure > far * (1.0 - when))
            return contact;
        before = when;
        when = min(when + max(sure, far / kLooks) / far, 1.0);
    }
    return contact;
}

struct Surfaces
{
    uint count;
    bool deadly;
    float bounce;
    float friction;
    // Where in the frame the step begins, and how much of it goes by a second.
    float from;
    float pace;
};

// Moves a ball on for `dt` at `velocity` times `factor`; `gained` is what a
// force added to it in the step. False when it dies of what it hits. `struck`:
// the way out of what it hit the hardest, and how fast it went into that, 0 for
// nothing: lying on something is not hitting it.
bool travel(inout float3 position, inout float3 velocity, float factor,
            float3 gained, float radius, float dt, Surfaces met, out float4 struck)
{
    struck = 0.0;
    float part = met.from;
    float3 carried = 0;
    // Into a corner is two or three; more is wedged, and goes with the last.
    for (int bounces = 0; bounces < 4; ++bounces) {
        const float3 target = position + velocity * factor * dt;
        const float partThen = part + met.pace * dt;
        Contact first;
        first.when = 2.0;
        first.at = 0;
        first.normal = 0;
        uint hit = 0;
        for (uint i = 0; i < met.count; ++i) {
            const uint at = i * 208;
            const float3x4 before = rowsAt(at), after = rowsAt(at + 48);
            const float4 a = float4(position, 1.0), b = float4(target, 1.0);
            const float4 shape = asfloat(colliders.Load4(at + 192));
            const Contact contact = contactOf(
                (uint)shape.w, shape.xyz, radius,
                along(mul(before, a), mul(after, a), part),
                along(mul(before, b), mul(after, b), partThen));
            if (contact.when < first.when) {
                first = contact;
                hit = at;
            }
        }
        if (first.when > 1.0) {
            position = target;
            return true;
        }

        part += met.pace * dt * first.when;
        dt *= 1.0 - first.when;
        const float3x4 toShape = rowsAt(hit + 48);
        const float3x4 before = rowsAt(hit + 96), after = rowsAt(hit + 144);
        const float3 placeBefore = mul(before, float4(first.at, 1.0));
        const float3 placeAfter = mul(after, float4(first.at, 1.0));
        position = along(placeBefore, placeAfter, part);
        const float3 outwards = mul((float3x3)after, first.normal);
        if (met.deadly) {
            struck = float4(outwards / max(length(outwards), 1e-12), length(velocity));
            return false;
        }

        // As the surface sees it.
        carried = (placeAfter - placeBefore) * met.pace;
        const float3 seen = mul((float3x3)toShape, velocity * factor - carried);
        const float into = -dot(seen, first.normal);
        if (into > 0.0 && abs(factor) > 1e-3) {
            // Lying there, it falls by a step's worth: no bounce to speak of,
            // and never still if it had one.
            const float weight = abs(dot(mul((float3x3)toShape, gained * factor), first.normal));
            const float bounce = into > 2.0 * weight ? met.bounce : 0.0;
            if (into > 2.0 * weight && into > struck.w)
                struck = float4(outwards / max(length(outwards), 1e-12), into);
            float3 slide = seen + first.normal * into;
            const float slip = length(slide);
            if (slip > 0.0)
                slide *= max(1.0 - met.friction * (1.0 + bounce) * into / slip, 0.0);
            velocity = (mul((float3x3)after, slide + first.normal * bounce * into) + carried) / factor;
        }
    }
    position += carried * dt;
    return true;
}
