// Light over a picture that may have holes: what bloom adds is seen where
// nothing was drawn too, and there it has to bring its own coverage.
#ifndef PH_GLOW_HLSLI
#define PH_GLOW_HLSLI

// `lit` is the surface's colour with the light on it and `light` the light
// alone, both as the target holds them; `cover` is how much of the pixel the
// surface has. The colour comes back straight. Over black it is the light
// exactly, and over anything else it lets through what it is not bright enough
// to hide.
float4 phLightOver(float3 lit, float3 light, float cover)
{
    float own = saturate(max(light.r, max(light.g, light.b)));
    float alpha = lerp(own, 1.0, cover);
    float3 color = lit * cover + light * (1.0 - cover);
    return float4(alpha > 0.0 ? color / alpha : lit, alpha);
}

#endif
