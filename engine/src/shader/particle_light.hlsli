#ifndef PH_PARTICLE_LIGHT_HLSLI
#define PH_PARTICLE_LIGHT_HLSLI

// What light a particle is in: one for all of it, as it is no thing with sides
// but a bit of dust or smoke.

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

float3 lightOnParticle(float3 world, float size)
{
    float3 sum = phFromAllRound();
    PhLightWalk walk = phLightsAt(world);
    int i;
    while (phNextLight(walk, i)) {
        PhLightSample lamp;
        if (!phSampleLight(i, world, lamp))
            continue;
        const float open = shinesOnParticle(i, world, size);
        // As a white wall sends it back, and as smoke does
        // (volume_light.comp.hlsl).
        if (open > 0.0)
            sum += lamp.radiance * (open * phThroughSmoke(i, world) *
                                    phThroughParticles(i, world, max(size, 1e-4)) / 3.14159265);
    }
    // One in a lamp gets no end of it.
    return min(sum, 60000.0);
}

#endif // PH_PARTICLE_LIGHT_HLSLI
