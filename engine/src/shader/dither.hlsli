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

// What was light in 16-bit floats, or worked out here, and is a signal of 8 bits
// from here on, as it is held there. Less of it the brighter it is: such a float
// holds a white of 8 bits only to within 0.11 of a step, and a dark colour as
// much closer as it is darker, and each has to come back as it was. In steps
// already: a texture may be off by a tenth of one in which it takes, and a blend
// would not know them.
// `way`: -1 for every other one of those that are added up in one place, so that
// what one is too bright the next is too dark.
float4 phLightTo8(float4 color, float2 pixel, float way = 1.0)
{
    color = saturate(color);
    color += phDither8(pixel).x * way * (1.0 - 0.25 * color);
    return round(saturate(color) * 255.0) / 255.0;
}

// The same where something dithered may have been before, faded or masked since:
// the pattern on its side, since what one has more of the other would too.
float4 phFadedTo8(float4 color, float2 pixel)
{
    return phLightTo8(color, floor(pixel.yx) + float2(37.0, 11.0));
}

// Of a straight colour that a blend multiplies by how opaque it is: before that,
// which leaves as much of it as of the colour, and how opaque it is by itself.
float4 phDitheredTo8(float4 color, float2 pixel)
{
    // All there but for what a power or a filter lost of it: in steps, exactly.
    if (color.a > 0.9995)
        return phLightTo8(float4(color.rgb, 1.0), pixel);
    const float3 rgb = saturate(color.rgb);
    return float4(rgb + phDither8(pixel) * (1.0 - 0.25 * rgb) /
                            max(color.a, 1.0 / 255.0),
                  phFadedTo8(color, pixel).a);
}

#endif
