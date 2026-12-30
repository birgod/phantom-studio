#ifndef PH_PARTICLE_LIGHT_HLSLI
#define PH_PARTICLE_LIGHT_HLSLI

// What light a particle is in: on the whole, as it is no thing with sides but a
// bit of dust or smoke, and how much more of it on each side as far as it is
// round.

#define PH_LIGHT_REG b2
#define PH_LIGHT_SPACE space1
#define PH_LIGHT_MAP_SPACE space0
#define PH_SHADOW_TEX_REG t1
#define PH_SHADOW_SMP_REG s1
#define PH_COOKIE_TEX_REG t2
#define PH_COOKIE_SMP_REG s2
#define PH_LIGHTS_REG t6
#include "environment.hlsli"
#include "lighting.hlsli"

Texture2D irradianceMap : register(t0, space0);
SamplerState irradianceSmp : register(s0, space0);
#include "light_all_round.hlsli"

// How much of one so large lies in the open: by four corners of it, none beside
// another.
float shinesOnParticle(int i, float3 world, float size)
{
    if (lightShadowTile(i).w < 0.5)
        return 1.0;
    float sum = 0.0;
    for (int k = 0; k < 4; ++k) {
        const float3 side = float3((k & 1) ? 0.25 : -0.25, (k & 2) ? 0.25 : -0.25,
                                   (k == 1 || k == 2) ? 0.25 : -0.25);
        sum += phShines(i, world + side * size) ? 0.25 : 0.0;
    }
    return sum;
}

struct ParticleLight
{
    float3 whole;
    // What faces one of three ways at right angles has as much more.
    float3 more[3];
};

// `roundness` of 0 to 1; of a ball, what faces a lamp has all of its light, what
// faces away from it none.
ParticleLight lightOnParticle(float3 world, float size, float3 ways[3], float roundness)
{
    ParticleLight light;
    light.whole = phFromAllRound();
    int way;
    for (way = 0; way < 3; ++way)
        light.more[way] = roundness > 0.0
            ? roundness * phFromAllRoundTowards(ways[way]) : (float3)0.0;
    PhLightWalk walk = phLightsAt(world);
    int i;
    while (phNextLight(walk, i)) {
        PhLightSample lamp;
        if (!phSampleLight(i, world, lamp))
            continue;
        const float open = shinesOnParticle(i, world, size);
        // As a white wall sends it back, and as smoke does
        // (volume_light.comp.hlsl).
        if (open <= 0.0)
            continue;
        // One in a lamp gets no end of it.
        const float3 all = min(lamp.radiance * (open * phThroughSmoke(i, world) *
                                                phThroughParticles(i, world, max(size, 1e-4)) /
                                                3.14159265),
                               60000.0);
        light.whole += all * (1.0 - 0.5 * roundness);
        for (way = 0; way < 3; ++way)
            light.more[way] += all * (0.5 * roundness * dot(ways[way], lamp.L));
    }
    return light;
}

#endif // PH_PARTICLE_LIGHT_HLSLI
