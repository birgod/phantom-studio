#ifndef PH_BLENDED_HLSLI
#define PH_BLENDED_HLSLI

// How what a surface sends to the eye comes into the picture. What the material
// says of that is in the fog's block, which every surface has: include
// fog.hlsli before.

// PhSurfaceMaterial3dResource::Laying, in fogAhead.w. By its opacity, over
// what is behind or added to it: 0.
#define PH_LAID_DEPTH 1    // only how far it is counts, not what it looks like
#define PH_LAID_MULTIPLY 2 // times what is behind
#define PH_LAID_SCREEN 3   // the darkness of the two, multiplied
#define PH_LAID_MIRRORS 4  // over it, but that what it mirrors does not fade
#define PH_LAID_WHOLE 5    // in its place, whatever its opacity: a cutout

int phLaid() { return (int)(fogAhead.w + 0.5); }

// `seen` is the light it sends to the eye, with the fog before it, and `shine`
// what of that it mirrors, without.
float4 phBlended(float3 seen, float3 shine, float3 world, float alpha)
{
    const int laid = phLaid();
    if (laid == PH_LAID_WHOLE)
        return float4(seen, 1.0);
    if (laid == PH_LAID_MULTIPLY)
        return float4(seen * alpha, alpha);
    // Of light brighter than white there is no darkness.
    if (laid == PH_LAID_SCREEN)
        return float4(saturate(seen) * alpha, alpha);
    if (laid == PH_LAID_MIRRORS)
        return float4(lerp(shine * (1.0 - phFogCoverOf(world)), seen, alpha), alpha);
    return float4(seen, alpha);
}

// Where in a pixel its samples are, from the middle of it: Direct3D's, Metal's
// and Vulkan's standard places.
float2 phSampleSpot(int count, int i)
{
    static const float2 two[2] = {float2(4, 4), float2(-4, -4)};
    static const float2 four[4] = {float2(-2, -6), float2(6, -2), float2(-6, 2), float2(2, 6)};
    static const float2 eight[8] = {float2(1, -3), float2(-1, 3),  float2(5, 1), float2(-3, -5),
                                    float2(-5, 5), float2(-7, -1), float2(3, 7), float2(7, -7)};
    return (count == 2 ? two[i % 2] : count == 4 ? four[i % 4] : eight[i % 8]) / 16.0;
}

// Which samples of the pixel something of the opacity `alpha` covers: those
// where it is at least `cutoff`, as far as can be told from how it changes; with
// no cutoff all. Where it is none the pixel is left out. fogShape.w is how many
// samples there are, 0 when the pixel is to be there or not as a whole.
uint phCutOut(float alpha, float cutoff)
{
    const float2 change = float2(ddx(alpha), ddy(alpha));
    const int count = (int)(fogShape.w + 0.5);
    if (cutoff <= 0.0)
        return 0xffffffffu;
    if (count < 2)
    {
        if (alpha < cutoff)
            discard;
        return 0xffffffffu;
    }
    uint covered = 0;
    [unroll] for (int i = 0; i < 8; ++i)
        if (i < count && alpha + dot(change, phSampleSpot(count, i)) >= cutoff)
            covered |= 1u << i;
    if (covered == 0)
        discard;
    return covered;
}

#endif // PH_BLENDED_HLSLI
