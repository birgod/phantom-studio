// What the vertex shaders that draw a system's particles (PhParticleSystem)
// share: as pictures that face the camera, and as bands. particles.comp.hlsl
// says what the buffers hold.

// With PH_PARTICLE_LIT they are lit by the scene, whose textures come first.
#ifdef PH_PARTICLE_LIT
#define PARTICLES_REG t3
#define OVER_LIFE_REG t4
#define THIRD_REG t5
#else
#define PARTICLES_REG t0
#define OVER_LIFE_REG t1
#define THIRD_REG t2
#endif
ByteAddressBuffer particles : register(PARTICLES_REG, space0);
ByteAddressBuffer overLife : register(OVER_LIFE_REG, space0);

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
    // z: there is a picture; w: how much of their brightness is up to the
    // light they are in.
    float4 sheet;
    // How far a point of the world is along the view, in metres: dot with
    // (point, 1).
    float4 away;
    // Trails: x: how long, in seconds; y: seconds since the newest point kept;
    // z: seconds from each point to the next; w: how wide, of the particle's
    // size.
    float4 trail;
    // x: points kept for each particle; y: which of them is the newest; z: how
    // many particles.
    uint4 band;
    // x: how much it is lit as a ball is.
    float4 body;
};

#define PH_FOG_REG b1
#define PH_FOG_SPACE space1
#include "fog.hlsli"
#ifdef PH_PARTICLE_LIT
#include "particle_light.hlsli"
#endif

struct Output
{
    float4 color : TEXCOORD0;
    // xy: where in the picture; z: metres along the view.
    float3 at : TEXCOORD1;
    // rgb: the light of the fog before it; a: how much that hides.
    float4 fog : TEXCOORD2;
#ifdef PH_MARK
    // One that lies over others is told from them by it.
    nointerpolation uint number : TEXCOORD3;
#endif
#ifdef PH_PARTICLE_SHADOW
    // How far from the light its middle is, and its size, which it is as thick
    // as.
    float2 along : TEXCOORD3;
#endif
#ifdef PH_PARTICLE_LIT
    // How much more light there is on what of a ball faces the camera, whose
    // edge is 1 from its middle.
    float3 facing : TEXCOORD3;
    float2 ball : TEXCOORD4;
#endif
    float4 position : SV_Position;
};

// Outside every clip plane.
Output nothing()
{
    Output output;
    output.position = float4(2.0, 2.0, 2.0, 1.0);
    output.color = 0;
    output.at = 0;
    output.fog = 0;
#ifdef PH_MARK
    output.number = 0;
#endif
#ifdef PH_PARTICLE_SHADOW
    output.along = 0;
#endif
#ifdef PH_PARTICLE_LIT
    output.facing = 0;
    output.ball = 0;
#endif
    return output;
}

static const float2 kCorners[6] = {
    float2(-1, -1), float2(1, -1), float2(-1, 1),
    float2(-1, 1), float2(1, -1), float2(1, 1)};

// One as it is at the moment drawn, a little after the last step.
struct Seen
{
    float age, life;
    float u;         // how much of its life is over
    float3 position; // in the world
    float3 flight;
    float4 color;    // a display's signal
    float size;
    uint number;
};

// By its place among those alive, the oldest 0.
Seen seenAt(uint place)
{
    const uint at = ((range.x + place) % range.y) * 48;
    const float4 positionAge = asfloat(particles.Load4(at));
    const float4 velocityLife = asfloat(particles.Load4(at + 16));
    const uint4 rest = particles.Load4(at + 32);
    Seen seen;
    seen.age = positionAge.w + looks.x;
    seen.life = velocityLife.w;
    seen.u = seen.life > 0.0 ? saturate(seen.age / seen.life) : 1.0;
    seen.number = rest.y;

    const float x = seen.u * 63.0;
    const uint entry = min((uint)x, 62u);
    const float4 life = lerp(asfloat(overLife.Load4(entry * 32)),
                             asfloat(overLife.Load4(entry * 32 + 32)), x - entry);
    const float2 factors = lerp(asfloat(overLife.Load2(entry * 32 + 16)),
                                asfloat(overLife.Load2(entry * 32 + 48)), x - entry);
    // One that has died stays where it did.
    const float3 moving = seen.age < seen.life ? velocityLife.xyz * factors.y : 0.0;
    seen.position = mul(model, float4(positionAge.xyz + moving * looks.x, 1.0)).xyz;
    seen.flight = mul((float3x3)model, moving);
    seen.color = float4(f16tof32(rest.z), f16tof32(rest.z >> 16),
                        f16tof32(rest.w), f16tof32(rest.w >> 16)) * tint * life;
    seen.size = asfloat(rest.x) * factors.x * right.w;
    return seen;
}

// The way from the camera to a point: from its place rather than square to its
// plane, so the six faces of a panorama meet.
float3 sightOf(float3 world)
{
    return eye.w > 0.5 ? eye.xyz : normalize(world - eye.xyz);
}

// `from`: the middle of what it is a corner of, which is `size` large; `corner`:
// which, of the ways `rightward` and `above`.
Output placed(float3 world, float2 uv, float4 color, uint number, float3 from, float size,
              float2 corner, float3 rightward, float3 above)
{
    Output output;
#ifdef PH_MARK
    output.number = number;
#endif
    output.position = mul(viewProjection, float4(world, 1.0));
#ifdef PH_PARTICLE_SHADOW
    // What is nearer to the light than all things is in its way as well.
    output.position.z = clamp(output.position.z, 0.0, max(output.position.w, 0.0));
    output.along = float2(eye.w > 0.5 ? dot(from, eye.xyz) : length(from - eye.xyz), size);
#endif
    output.at = float3(uv, dot(away, float4(world, 1.0)));
    const float hidden = phFogCoverOf(world);
    output.fog = float4(phFogLightOf(world) * hidden, hidden);
    // Authored for the display, drawn as light: the 2.2 the post chain puts
    // back.
    output.color = float4(pow(max(color.rgb, 0.0), 2.2) * looks.z, saturate(color.a));
#ifdef PH_PARTICLE_LIT
    const float3 ways[3] = {rightward, above, -sightOf(from)};
    const ParticleLight light = lightOnParticle(from, size, ways, body.x);
    // A picture goes on to its corners, and is of a ball around it.
    output.ball = corner * (sheet.z > 0.5 ? 0.70710678 : 1.0);
    output.facing = output.color.rgb * light.more[2] * sheet.w;
    // That grows evenly from side to side, as what is between corners does.
    output.color.rgb *= lerp((float3)1.0,
                             light.whole + light.more[0] * output.ball.x +
                                 light.more[1] * output.ball.y,
                             sheet.w);
#endif
    return output;
}
