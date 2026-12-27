#ifndef PH_THIN_FILM_HLSLI
#define PH_THIN_FILM_HLSLI

// What a film about as thin as light's waves are long makes of what a surface
// mirrors: soap, oil on water, tempered steel. After Belcour and Barla, "A
// Practical Extension to Microfacet Theory for the Modeling of Varying
// Iridescence" (2017). Include brdf.hlsli before.

float3 phFilmF0(float3 to, float from)
{
    const float3 f = (to - from) / (to + from);
    return f * f;
}

// How much of light whose ways differ by `way` metres, and which turned by
// `turned` on them, adds up as it is seen: linear red, green and blue.
float3 phFilmSeen(float way, float3 turned)
{
    const float phase = 2.0 * PH_PI * way;
    // The eye's three curves, as bells; red has a second one.
    const float3 high = float3(5.4856e-13, 4.4201e-13, 5.2481e-13);
    const float3 at = float3(1.6810e+06, 1.7953e+06, 2.2084e+06);
    const float3 wide = float3(4.3278e+09, 9.3046e+09, 6.6121e+09);
    float3 xyz = high * sqrt(2.0 * PH_PI * wide) * cos(at * phase + turned) *
                 exp(-phase * phase * wide);
    xyz.x += 9.7470e-14 * sqrt(2.0 * PH_PI * 4.5282e+09) *
             cos(2.2399e+06 * phase + turned.x) *
             exp(-4.5282e+09 * phase * phase);
    xyz /= 1.0685e-7;
    return float3(dot(float3(3.2404542, -1.5371385, -0.4985314), xyz),
                  dot(float3(-0.9692660, 1.8760108, 0.0415560), xyz),
                  dot(float3(0.0556434, -0.2040259, 1.0572252), xyz));
}

// What it mirrors at an angle of the cosine `cosAir`, of what mirrors `F0` head
// on without a film; `thickness` in nanometres.
float3 phFilmFresnel(float cosAir, float3 F0, float thickness, float ior)
{
    // One that is hardly there is not there.
    const float film = lerp(1.0, max(ior, 1.0), smoothstep(0.0, 0.03, thickness));
    const float cosFilm =
        sqrt(max(1.0 - (1.0 - cosAir * cosAir) / (film * film), 0.0));

    // Off the film, and off what is under it.
    const float above = phFresnelSchlick(cosAir, phFilmF0((float3)film, 1.0)).x;
    const float through = 1.0 - above;
    const float3 root = sqrt(clamp(F0, 0.0, 0.9999));
    const float3 base = (1.0 + root) / (1.0 - root);
    const float3 below = phFresnelSchlick(cosFilm, phFilmF0(base, film));
    // Light turns half a wave where it is thrown back by what is denser.
    const float3 turned = PH_PI + select(base < film, (float3)PH_PI, (float3)0.0);

    const float3 both = clamp(above * below, 1e-5, 0.9999);
    const float3 step = sqrt(both);
    const float3 again = through * through * below / (1.0 - both);
    float3 sum = above + again;
    float3 share = again - through;
    const float way = 2.0 * film * thickness * 1e-9 * cosFilm;
    for (int m = 1; m <= 2; ++m)
    {
        share *= step;
        sum += share * 2.0 * phFilmSeen(m * way, m * turned);
    }
    return saturate(sum);
}

// The same as what is mirrored head on, for all that goes by that: at this
// angle it comes to the film's again (phFresnelSchlick).
float3 phFilmedF0(float NdotV, float3 F0, float thickness, float ior)
{
    const float rim = min(pow(clamp(1.0 - NdotV, 0.0, 1.0), 5.0), 0.99);
    return saturate((phFilmFresnel(NdotV, F0, thickness, ior) - rim) / (1.0 - rim));
}

#endif // PH_THIN_FILM_HLSLI
