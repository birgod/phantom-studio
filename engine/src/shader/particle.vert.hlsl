// The particles of a system as quads that face the camera, six vertices each
// and no vertex buffer.

#include "particle_draw.hlsli"
#include "particle_hash.hlsli"

// Pairs, the second of each a particle by its place among those alive: from
// the back (particle_keys.comp.hlsl).
ByteAddressBuffer order : register(THIRD_REG, space0);

Output main(uint vertexId : SV_VertexID)
{
    uint place = vertexId / 6;
    if (range.w != 0)
        place = order.Load(place * 8 + 4);
    const Seen seen = seenAt(place);
    if (seen.age >= seen.life)
        return nothing();

    const float3 center = seen.position;
    float4 color = seen.color;
    float size = seen.size;
    // One smaller than two pixels would come and go between the samples, being
    // fainter towards its edge: that size, and as much fainter.
    const float least = 2.0 * up.w * abs(mul(viewProjection, float4(center, 1.0)).w);
    if (size < least) {
        color.a *= (size * size) / (least * least);
        size = least;
    }
    if (size <= 0.0 || color.a <= 0.0)
        return nothing();

    const float3 sight = sightOf(center);
    float3 v = up.xyz - sight * dot(up.xyz, sight);
    v = dot(v, v) > 1e-8 ? normalize(v) : right.xyz;
    float3 h = cross(v, sight);
    h = dot(h, right.xyz) < 0.0 ? -h : h;

    const float2 corner = kCorners[vertexId % 6];
    float2 extent = 0.5 * size;
    if (looks.y >= 0.0) {
        const float3 across = seen.flight - sight * dot(seen.flight, sight);
        const float speed = length(across);
        if (speed > 1e-6) {
            v = across / speed;
            h = cross(v, sight);
        }
        extent.y += 0.5 * speed * looks.y;
    } else {
        Random random = randomOf(seen.number, range.z, 1);
        const float turn = between(random, turning.xy) + between(random, turning.zw) * seen.age;
        float s, c;
        sincos(turn, s, c);
        const float3 turned = h * c + v * s;
        v = v * c - h * s;
        h = turned;
    }

    // The picture's top is the particle's.
    float2 uv = float2(corner.x, -corner.y) * 0.5 + 0.5;
    const uint pictures = (uint)(sheet.x * sheet.y);
    if (pictures > 1) {
        const uint picture = looks.w > 0.0
            ? (uint)(seen.age * looks.w) % pictures
            : min((uint)(seen.u * pictures), pictures - 1);
        const uint columns = (uint)sheet.x;
        uv = (uv + float2(picture % columns, picture / columns)) / sheet.xy;
    }
    return placed(center + h * corner.x * extent.x + v * corner.y * extent.y, uv, color,
                  seen.number * 2, center, size, corner, h, v);
}
