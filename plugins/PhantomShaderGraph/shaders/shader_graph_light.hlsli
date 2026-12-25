#ifndef PH_SHADER_GRAPH_LIGHT_HLSLI
#define PH_SHADER_GRAPH_LIGHT_HLSLI

// The scene's lights one by one, for a graph that says what becomes of each
// (PhShaderWriter::sumOfLights), after pbr_surface.hlsli and
// shader_graph_surface.hlsli.

struct PhGraphLight
{
    int index;
    float3 direction; // to it, normalized; of one with a size, to its middle
    // Times a surface's colour what that gives back where it faces the light: a
    // matt one as the Pbr shading has it.
    float3 color;
    float shadow; // 0 in the shadow, 1 in the light
    bool reaches;
    PhLightSample from;
};

// `facet` is phFacet() and `lamp` phLampOcclusion(), once for all of them.
PhGraphLight phGraphLightOf(int index, PhGraphPoint at, float3 normal,
                            float3 facet, float lamp)
{
    PhGraphLight light;
    light.index = index;
    light.reaches = phSampleLight(index, at.drawn, light.from);
    light.direction = light.from.L;
    light.color = 0.0;
    light.shadow = 0.0;
    if (light.reaches)
    {
        light.color = light.from.radiance * (lamp / PH_PI);
        light.shadow = phShadowFactor(index, at.drawn,
                                      max(dot(normal, light.direction), 0.0),
                                      facet);
    }
    return light;
}

// How much what faces along `normal` faces it: 1 all of it, 0 from the side, and
// below that away from it.
float phGraphFacing(PhGraphLight light, PhGraphPoint at, float3 normal)
{
    const float facing = dot(normal, light.direction);
    if (!light.reaches)
        return facing;
    const float falling = phFalling(light.index, at.drawn, normal, light.from);
    return falling > 0.0 ? falling : min(facing, 0.0);
}

// How near the eye is to where a mirror there throws the light: 1 right in it.
float phGraphHighlight(PhGraphLight light, PhGraphPoint at, float3 normal)
{
    const float3 way = light.reaches
        ? phHighlightWay(light.index, at.drawn, normal, at.view, light.from)
        : light.direction;
    return saturate(dot(normal, phGraphNormalize(way + at.view, normal)));
}

#endif // PH_SHADER_GRAPH_LIGHT_HLSLI
