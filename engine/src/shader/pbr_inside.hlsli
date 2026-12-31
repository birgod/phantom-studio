#ifndef PH_PBR_INSIDE_HLSLI
#define PH_PBR_INSIDE_HLSLI

// What a PBR surface that light goes into comes to: with
// PH_SURFACE_TRANSMISSION the light comes through from behind, with
// PH_SURFACE_SUBSURFACE it comes out again beside. Include pbr_surface.hlsli,
// fog.hlsli, blended.hlsli and transmission.hlsli or subsurface.hlsli before.

#ifdef PH_SURFACE_TRANSMISSION
// Lets surface.transmission of the light through; surface.behind is filled in
// here. `isThere`: somebody took a picture of what is behind. Of `color` see
// phLeftOfLight, of `thickness` phSeenBehind. Where `opacity` is less than 1
// what is behind shows unbent as well.
float4 phShadeThrough(PhPbrSurface surface, PhSpotView view, bool isThere,
                      float3 color, float depth, float thickness,
                      float3 worldPos, float3 V, float opacity)
{
    surface = phDecoratedPbr(surface, worldPos);
    const float3 N = surface.normal;
    const float ior = max(surface.specularIor, 1.0);
    const float roughness = phRoughnessBelow(surface);
    float4 behind;
    if (isThere)
        behind = phSeenBehind(view, worldPos, N, V, roughness, ior, thickness);
    else
        // Nobody took a picture: what is all round, then.
        behind = float4(phMirroredAround(
            worldPos,
            thickness > 0.0 ? refract(-V, N, 1.0 / ior) : -V, roughness), 1.0);
    // The air up to here is in that already, and comes over all of this below.
    const float cover = phFogCoverOf(worldPos);
    const float3 left = phLeftOfLight(color, depth, thickness);
    surface.behind =
        max(behind.rgb - fogLight.rgb * cover, 0.0) / max(1.0 - cover, 1e-3) * left;
    const float3 shaded = phFogged(phShadeDecorated(surface, worldPos, V), worldPos);
    // Nothing blends this: where nothing is behind, as much as comes through is
    // left open, and what is of less than full opacity has what is behind it
    // unbent.
    const float through =
        dot(phSentThrough * left, (float3)(1.0 / 3.0)) * (1.0 - cover);
    const float4 drawn = float4(shaded, 1.0 - through * (1.0 - behind.a));
    if (opacity >= 1.0 || !isThere)
        return drawn;
    float4 fades = lerp(phWideBehind(saturate(phSpotOf(view, worldPos).xy), 0.0), drawn,
                        saturate(opacity));
    if (phLaid() == PH_LAID_MIRRORS)
        fades.rgb += phShine * ((1.0 - cover) * (1.0 - saturate(opacity)));
    return fades;
}
#endif

#ifdef PH_SURFACE_SUBSURFACE
// Has surface.subsurface of the light go into it. `isThere`: the light that all
// such surfaces get has been drawn. `radius` is in metres, for each colour.
float4 phShadeScattering(PhPbrSurface surface, PhSpotView view, bool isThere,
                         float3 color, float3 radius, float3 worldPos, float3 V,
                         float alpha)
{
    surface = phDecoratedPbr(surface, worldPos);
    surface.subsurfaceColor = color;
    float3 light = phShadeDecorated(surface, worldPos, V);
    const float inside = surface.subsurface * (1.0 - surface.metalness);
    const bool scatters = inside > 0.0;
    if (mirrorParams.w > 0.5)
        return float4(phGiven, scatters ? dot(view.rows[3], float4(worldPos, 1.0)) : 0.0);
    if (mirrorParams.x == 1.0)
        return float4(light, alpha);
    if (scatters)
    {
        if (isThere)
            phGiven = phScattered(view, worldPos, phGiven, phScatterLength(color, radius));
        light += phGiven * color * inside;
    }
    return phBlended(phFogged(light, worldPos), phShine, worldPos, alpha);
}
#endif

#endif // PH_PBR_INSIDE_HLSLI
