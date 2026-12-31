// A canvas where it is shown, in whatever size. Its mip levels are of 8 bits as
// it is and nobody dithered them: read from those, a slow falloff has bands. So
// down to a quarter of its size it is read as it is, in four places of each
// pixel, and below from a level as much larger than the pixels.
#ifndef PH_MADE_SMALLER_HLSLI
#define PH_MADE_SMALLER_HLSLI

float4 phMadeSmaller(Texture2D picture, SamplerState smp, float2 uv)
{
    float2 size;
    picture.GetDimensions(size.x, size.y);
    const float2 right = ddx(uv), down = ddy(uv);
    // How many texels a pixel is wide and high.
    const float2 wide = float2(length(right * size), length(down * size));
    const float most = max(wide.x, wide.y);
    if (most < 1.005)
        return picture.Sample(smp, uv);
    // From the middle to where a filter two texels wide takes in half of it.
    const float2 off = max(select(wide < 2.0, (wide - 1.0) * 0.5, wide * 0.25), 0.0) /
                       max(wide, 1e-6);
    const float2 x = right * off.x, y = down * off.y;
    // A little more than 0, which a sampler would take for a larger picture.
    const float level = max(log2(most * 0.25), 1.0 / 64.0);
    return (picture.SampleLevel(smp, uv - x - y, level) +
            picture.SampleLevel(smp, uv + x - y, level) +
            picture.SampleLevel(smp, uv - x + y, level) +
            picture.SampleLevel(smp, uv + x + y, level)) * 0.25;
}

#endif
