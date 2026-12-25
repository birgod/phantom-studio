// What the forces about them do to particles (PhParticleSystem::Force). The one
// that includes this declares `forces`, 512 bytes each, and curl(): from the
// space the particles move in to the force's own frame, where a metre is a
// metre, at the frame's start and at its end, the two ways back, three rows
// each; then half its size and its kind, its axis and its area, its strength,
// a wind's grip, its falloff, how it grows (areaShare),
// a swirl's size and speed, where a surface's or the air's field begins, and
// from byte 256 on its falloff's curve. A surface's frame is that of its
// mesh; the first of its size is how far from it it works, in metres, and the
// second what a metre is where the particles move. It declares `fields`, too
// (distance_field.hlsli).

#include "area_share.hlsli"
#include "distance_field.hlsli"
#ifdef PH_FORCES_OF_AIR
#include "air_field.hlsli"
#endif

float3x4 forceRows(uint at)
{
    return float3x4(asfloat(forces.Load4(at)), asfloat(forces.Load4(at + 16)),
                    asfloat(forces.Load4(at + 32)));
}

struct Pull
{
    float3 push; // an acceleration
    float grip;  // how fast the winds take it along, a second, all together
    float3 blow; // each wind's velocity times its grip
    bool ends;
};

// `part`: how far between the frame's start and its end; `pace`: how much of it
// goes by a second; `now`: in seconds.
Pull pullAt(float3 position, uint count, float part, float pace, float now)
{
    Pull pull;
    pull.push = 0;
    pull.grip = 0;
    pull.blow = 0;
    pull.ends = false;
    for (uint i = 0; i < count; ++i) {
        const uint at = i * 512;
        const float3x4 before = forceRows(at);
        const float3x4 to = before + (forceRows(at + 48) - before) * part;
        const float3 p = mul(to, float4(position, 1.0));
        const float4 sizeKind = asfloat(forces.Load4(at + 192));
        const float4 axisArea = asfloat(forces.Load4(at + 208));
        const float4 how = asfloat(forces.Load4(at + 224));
        const uint kind = (uint)sizeKind.w;
        const uint area = (uint)axisArea.w;

        const float3x4 backBefore = forceRows(at + 96);
        const float3x4 back = backBefore + (forceRows(at + 144) - backBefore) * part;
        float far = areaOut(p, sizeKind.xyz, area);
        float3 toSurface = 0;
        float metres = 0.0;
        if (kind == 5) { // Surface
            toSurface = mul((float3x3)back, fieldAt(asfloat(forces.Load(at + 248)), p).nearest - p);
            metres = length(toSurface) / sizeKind.y;
            far = metres / sizeKind.x;
        }
        const uint grows = (uint)how.w;
        if (kind == 4) { // Kill
            if (area == 0 || (far > 1.0) == ((grows & 1) != 0))
                pull.ends = true;
            continue;
        }
        const float share = areaShare(far, area, how.z, grows, forces, at + 256);
        if (share <= 0.0)
            continue;

        if (kind == 5) {
            // Less and less for the last of the way, so that the grip brings
            // it to rest there and not past it.
            const float strength = how.x * sizeKind.y;
            const float most = area == 0 ? 0.25 : 0.25 * sizeKind.x;
            const float last = how.x > 0.0 ? clamp(4.0 * how.x / max(how.y * how.y, 1e-6), 1e-3, max(most, 1e-3))
                                           : 1e-3;
            if (metres > 0.0)
                pull.push += toSurface / (metres * sizeKind.y) * strength * min(metres / last, 1.0) * share;
            pull.grip += how.y * share;
            continue;
        }

#ifdef PH_FORCES_OF_AIR
        if (kind == 6) { // Field; its box takes the air along as it moves
            const float3 carried = mul(forceRows(at + 144) - backBefore, float4(p, 1.0)) * pace;
            const float3 air = mul((float3x3)back, airAt(asfloat(forces.Load(at + 248)), p));
            pull.grip += how.y * share;
            pull.blow += (air * how.x + carried) * how.y * share;
            continue;
        }
#endif

        const float3 axis = axisArea.xyz;
        float3 way;
        if (kind == 0) { // Attract; fades out where it has no direction
            way = -p / sqrt(dot(p, p) + 1e-4);
        } else if (kind == 1) { // Vortex
            const float3 across = p - axis * dot(axis, p);
            way = cross(axis, across) / sqrt(dot(across, across) + 1e-4);
        } else if (kind == 2) { // Wind
            way = axis;
        } else { // Turbulence
            const float2 swirl = asfloat(forces.Load2(at + 240));
            way = curl(p / swirl.x, now * swirl.y);
        }
        way = mul((float3x3)back, way) * how.x;
        if (kind == 2) {
            pull.grip += how.y * share;
            pull.blow += way * how.y * share;
        } else {
            pull.push += way * share;
        }
    }
    return pull;
}
