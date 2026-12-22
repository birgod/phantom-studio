// Less than one step of an 8-bit channel, so that a slow falloff of light does
// not come out as bands. Fixed to the pixel and not to the time: a pattern that
// moved would cost a recording its bits.
#ifndef PH_DITHER_HLSLI
#define PH_DITHER_HLSLI

// Jimenez's interleaved gradient noise: every value once in a small
// neighbourhood, which the eye averages better than white noise.
float3 phDither8(float2 pixel)
{
    float noise = frac(52.9829189 * frac(dot(floor(pixel), float2(0.06711056, 0.00583715))));
    // Just short of half a step either way: a value 8 bits hold exactly stays.
    return (float3)((noise - 0.5) * 0.98 / 255.0);
}

#endif
