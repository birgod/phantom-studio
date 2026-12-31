#ifndef PH_TRANSLUCENT_HLSLI
#define PH_TRANSLUCENT_HLSLI

// Light that comes all the way through something it goes into, from its far side:
// an ear, a candle, a grape. Include lighting.hlsli before.

// What is left of light that goes in all over one side, `far` metres on. It is
// what the fit of subsurface.hlsli sends further than that, added up over the
// side: all of it where there is nothing between.
float3 phLeftInside(float far, float3 lengths)
{
    const float3 by = far / max(lengths, 1e-7);
    return (exp(-by) + 3.0 * exp(-by / 3.0)) * 0.25;
}

// How many metres before `worldPos` the map of light `i` has the first thing on
// its way; below 0 where it knows of none. `aside` is in pixels of the map, and
// `pixel` how large one is there.
float phMetresInside(int i, float3 worldPos, float2 aside, out float pixel)
{
    pixel = 0.0;
    if ((int)lightDirectionKind(i).w == PH_LIGHT_DIRECTIONAL)
    {
        const float4x4 view = lightShadowViewProjection(i);
        const float3 at = mul(view, float4(worldPos, 1.0)).xyz;
        float3 part = float3(0.0, 0.0, 1.0);
        float3 tile = lightShadowTile(i).xyz;
        if (phCascadesOf(i) > 0)
        {
            const int k = phCascadeAt(i, at.xy, 0.99);
            if (k < 0)
                return -1.0;
            part = lightCascade(i, k);
            tile = phTileBeside(tile, k, 2);
        }
        const float2 spot = at.xy * part.z + part.xy;
        if (any(abs(spot) > 1.0) || at.z < 0.0 || at.z > 1.0)
            return -1.0;
        const float pixels = round(tile.z / shadowParams.x);
        pixel = 2.0 / (length(view[0].xyz) * part.z * pixels);
        const float2 here = float2(spot.x + 1.0, 1.0 - spot.y) * 0.5 * pixels;
        const float2 tap = clamp(floor(here + aside), 0.0, pixels - 1.0) + 0.5;
        const float mapped =
            shadowAtlasMap.SampleLevel(shadowAtlasSmp, tile.xy + tap * shadowParams.x, 0).r;
        return (at.z - mapped) / length(view[2].xyz);
    }

    const float3 way = worldPos - lightPositionRange(i).xyz;
    if (!phLooksAllRound(i) && !phDepthMapProject(lightShadowViewProjection(i), worldPos,
                                                  lightShadowTile(i).xyz).inside)
        return -1.0;
    pixel = phSightOf(i, way).pixel;
    const float3 across = normalize(abs(way.y) < 0.9 * length(way)
                                        ? cross(way, float3(0.0, 1.0, 0.0))
                                        : cross(way, float3(1.0, 0.0, 0.0)));
    const float3 up = normalize(cross(way, across));
    const float first = phFirstAlong(i, way + (across * aside.x + up * aside.y) * pixel);
    return (1.0 - first) * length(way);
}

// What of light `i` comes out at `worldPos` that fell on the far side. How far
// that is its map says, and so what stands before that side takes the light too.
// Without a map, and where that has nothing thicker than it can tell, it is as
// `thickness` says.
float3 phThroughInside(int i, float3 worldPos, float3 lengths, float thickness)
{
    const float3 otherwise = phLeftInside(thickness, lengths);
    if (shadowParams.y <= 0.0 || lightShadowTile(i).w < 0.5)
        return otherwise;
    float3 sum = (float3)0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            float pixel;
            const float metres = phMetresInside(i, worldPos, float2(x, y), pixel);
            sum += metres > 1.5 * pixel ? phLeftInside(metres, lengths) : otherwise;
        }
    return sum / 9.0 * phThroughAir(i, worldPos);
}

#endif // PH_TRANSLUCENT_HLSLI
