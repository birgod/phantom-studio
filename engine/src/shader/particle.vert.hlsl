// The particles of a system (PhParticleSystem) as quads that face the camera,
// six vertices each and no vertex buffer. particles.comp.hlsl says what the
// buffers hold.

#include "particle_hash.hlsli"

ByteAddressBuffer particles : register(t0, space0);
ByteAddressBuffer overLife : register(t1, space0);
// Pairs, the second of each a particle by its place among those alive: from
// the back (particle_keys.comp.hlsl).
ByteAddressBuffer order : register(t2, space0);

cbuffer ParticleBlock : register(b0, space1)
{
    float4x4 viewProjection;
    float4x4 model;
    // The camera's right and up in the world; right.w: the size's scale;
    // up.w: a pixel's height in the world, at a clip w of 1.
    float4 right;
    float4 up;
    // xyz: where the camera is, or with w = 1 (no perspective) the way it
    // looks.
    float4 eye;
    // x: the slot of the oldest; y: slots; z: the seed; w: drawn in `order`
    // rather than oldest first.
    uint4 range;
    // x: seconds since the last step; y: how long a stretched one is, in
    // seconds of its flight, below 0 for a billboard; z: brightness; w: the
    // sheet's pictures a second, 0 for once over the life.
    float4 looks;
    // Radians, and radians a second.
    float4 turning;
    float4 tint;
    // xy: the sheet's columns and rows.
    float4 sheet;
    // How far a point of the world is along the view, in metres: dot with
    // (point, 1).
    float4 away;
};

struct Output
{
    float4 color : TEXCOORD0;
    // xy: where in the picture; z: metres along the view.
    float3 at : TEXCOORD1;
    float4 position : SV_Position;
};

static const float2 kCorners[6] = {
    float2(-1, -1), float2(1, -1), float2(-1, 1),
    float2(-1, 1), float2(1, -1), float2(1, 1)};

Output main(uint vertexId : SV_VertexID)
{
    Output output;
    // Nothing: outside every clip plane.
    output.position = float4(2.0, 2.0, 2.0, 1.0);
    output.color = 0;
    output.at = 0;

    uint place = vertexId / 6;
    if (range.w != 0)
        place = order.Load(place * 8 + 4);
    const uint at = ((range.x + place) % range.y) * 48;
    const float4 positionAge = asfloat(particles.Load4(at));
    const float4 velocityLife = asfloat(particles.Load4(at + 16));
    const float age = positionAge.w + looks.x;
    if (age >= velocityLife.w)
        return output;
    const uint4 rest = particles.Load4(at + 32);

    const float u = saturate(age / velocityLife.w);
    const float x = u * 63.0;
    const uint entry = min((uint)x, 62u);
    const float4 life = lerp(asfloat(overLife.Load4(entry * 32)),
                             asfloat(overLife.Load4(entry * 32 + 32)), x - entry);
    const float2 factors = lerp(asfloat(overLife.Load2(entry * 32 + 16)),
                                asfloat(overLife.Load2(entry * 32 + 48)), x - entry);

    const float3 moving = velocityLife.xyz * factors.y;
    const float3 center = mul(model, float4(positionAge.xyz + moving * looks.x, 1.0)).xyz;
    const float4 middle = mul(viewProjection, float4(center, 1.0));

    float4 color = float4(f16tof32(rest.z), f16tof32(rest.z >> 16),
                          f16tof32(rest.w), f16tof32(rest.w >> 16)) * tint * life;
    float size = asfloat(rest.x) * factors.x * right.w;
    // One smaller than a pixel would come and go between the samples: a
    // pixel's size, and as much fainter.
    const float pixel = up.w * abs(middle.w);
    if (size < pixel) {
        color.a *= (size * size) / (pixel * pixel);
        size = pixel;
    }
    if (size <= 0.0 || color.a <= 0.0)
        return output;

    // Facing the camera's place rather than its plane, so the six faces of a
    // panorama meet.
    const float3 sight = eye.w > 0.5 ? eye.xyz : normalize(center - eye.xyz);
    float3 v = up.xyz - sight * dot(up.xyz, sight);
    v = dot(v, v) > 1e-8 ? normalize(v) : right.xyz;
    float3 h = cross(v, sight);
    h = dot(h, right.xyz) < 0.0 ? -h : h;

    const float2 corner = kCorners[vertexId % 6];
    float2 extent = 0.5 * size;
    if (looks.y >= 0.0) {
        const float3 flight = mul((float3x3)model, moving);
        const float3 seen = flight - sight * dot(flight, sight);
        const float speed = length(seen);
        if (speed > 1e-6) {
            v = seen / speed;
            h = cross(v, sight);
        }
        extent.y += 0.5 * speed * looks.y;
    } else {
        Random random = randomOf(rest.y, range.z, 1);
        const float turn = between(random, turning.xy) + between(random, turning.zw) * age;
        float s, c;
        sincos(turn, s, c);
        const float3 turned = h * c + v * s;
        v = v * c - h * s;
        h = turned;
    }
    const float3 world = center + h * corner.x * extent.x + v * corner.y * extent.y;
    output.position = mul(viewProjection, float4(world, 1.0));

    // The picture's top is the particle's.
    float2 uv = float2(corner.x, -corner.y) * 0.5 + 0.5;
    const uint pictures = (uint)(sheet.x * sheet.y);
    if (pictures > 1) {
        const uint picture = looks.w > 0.0
            ? (uint)(age * looks.w) % pictures
            : min((uint)(u * pictures), pictures - 1);
        const uint columns = (uint)sheet.x;
        uv = (uv + float2(picture % columns, picture / columns)) / sheet.xy;
    }
    output.at = float3(uv, dot(away, float4(world, 1.0)));
    // Authored for the display, drawn as light: the 2.2 the post chain puts
    // back.
    output.color = float4(pow(max(color.rgb, 0.0), 2.2) * looks.z, saturate(color.a));
    return output;
}
