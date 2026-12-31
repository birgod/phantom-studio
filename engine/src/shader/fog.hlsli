#ifndef PH_FOG_HLSLI
#define PH_FOG_HLSLI

// Air that hides what is far and lights up itself. As thick everywhere up to a
// height, and thinning out above it, which adds up along a line in closed
// form. The opaque part of a view gets it at once, from its depth
// (fog.frag.hlsl); what blends over that says itself how far it is.
//
// Which register its block is at depends on what the including stage has
// before it: PH_FOG_REG and PH_FOG_SPACE name it.
#if !defined(PH_FOG_REG) || !defined(PH_FOG_SPACE)
#error "define PH_FOG_REG and PH_FOG_SPACE before including fog.hlsli"
#endif

// Must match PhFogUniform in PhFog.hpp.
cbuffer FogBlock : register(PH_FOG_REG, PH_FOG_SPACE)
{
    // rgb: its light, linear, but for what the surroundings give (phFogLight);
    // w: how thick it is, a metre. 0 is none.
    float4 fogLight;
    // x: the height it is even up to; y: how fast it thins above, a metre;
    // z: how far from the eye it begins; w: blended.hlsli's.
    float4 fogShape;
    // xyz: where the eye is; w: 1 where the view has no perspective.
    float4 fogEye;
    float4 fogAhead; // xyz: the way the view looks; w: blended.hlsli's
    // x: the most it hides; y: how far from the eye it ends.
    float4 fogLimits;
    // The surroundings' light, one of red, green and blue each: xyz how much
    // more of it comes from that way, w what comes from all round.
    float4 fogAround[3];
};

// Of the thickness below: at a height above where it begins to thin.
float phFogAt(float above)
{
    return above <= 0.0 ? 1.0 : exp(-fogShape.y * above);
}

// That, added up from 0 to `above`.
float phFogUpTo(float above)
{
    return above <= 0.0 || fogShape.y <= 0.0
        ? above : (1.0 - exp(-fogShape.y * above)) / fogShape.y;
}

// How much of what is `far` metres from `from` along `way` it hides, 0 to 1.
float phFogCover(float3 from, float3 way, float far)
{
    const float metres = min(far, fogLimits.y) - fogShape.z;
    if (fogLight.w <= 0.0 || metres <= 0.0)
        return 0.0;
    const float begin = from.y + way.y * fogShape.z - fogShape.x;
    const float rise = way.y * metres;
    // Along a level line the sums' difference is of nothing.
    const float mean = abs(rise) < 1e-2
        ? phFogAt(begin + 0.5 * rise)
        : (phFogUpTo(begin + rise) - phFogUpTo(begin)) / rise;
    return min(1.0 - exp(-fogLight.w * mean * metres), fogLimits.x);
}

// Its light, looking along `way`.
float3 phFogLight(float3 way)
{
    const float4 from = float4(way, 1.0);
    return max(fogLight.rgb + float3(dot(fogAround[0], from), dot(fogAround[1], from),
                                     dot(fogAround[2], from)),
               0.0);
}

float3 phFogLightOf(float3 world)
{
    const float3 to = world - fogEye.xyz;
    return phFogLight(fogEye.w > 0.5 ? fogAhead.xyz : to / max(length(to), 1e-6));
}

float phFogCoverOf(float3 world)
{
    if (fogLight.w <= 0.0)
        return 0.0;
    const float3 to = world - fogEye.xyz;
    if (fogEye.w > 0.5) {
        const float ahead = dot(to, fogAhead.xyz);
        return phFogCover(world - fogAhead.xyz * ahead, fogAhead.xyz, ahead);
    }
    const float far = length(to);
    return far > 0.0 ? phFogCover(fogEye.xyz, to / far, far) : 0.0;
}

// Light from a point as the eye gets it.
float3 phFogged(float3 light, float3 world)
{
    const float cover = phFogCoverOf(world);
    return cover > 0.0 ? lerp(light, phFogLightOf(world), cover) : light;
}

#endif // PH_FOG_HLSLI
