#ifndef PH_COLORADJUST_HLSLI
#define PH_COLORADJUST_HLSLI

// Colour correction of a straight, display-encoded colour. The C++ side of
// both is in render/ (PhColorAdjust::apply, PhColorLut::sample), and
// the render test holds the two together.

// Gain, brightness, contrast, saturation and hue are all affine in RGB, so
// they arrive folded into one matrix: `rowR/G/B` are its rows, xyz the
// coefficients and w the offset. That leaves the order of those operations
// written in exactly one place -- PhColorAdjust::matrix -- and only the clamp
// and the gamma to agree on here.
float3 phColorAdjust(float3 color, float4 rowR, float4 rowG, float4 rowB,
                     float gammaExponent)
{
    float4 c = float4(color, 1.0);
    float3 adjusted = float3(dot(rowR, c), dot(rowG, c), dot(rowB, c));
    return pow(saturate(adjusted), gammaExponent);
}

// A 3D table stored as a grid of 2D tiles (PhColorLut::layout): one
// size x size tile per blue step, red across a tile and green down it, tiles
// in rows of `grid.y`. `grid` is (size, columns, rows).
//
// Two bilinear taps, one in each of the tiles either side of the blue value,
// mixed by `blend`: the sampler interpolates red and green, and blue is the
// caller's. Where to read is answered here; the caller owns the texture, as
// with the depth map lookups.
//
// ⚠️ The taps go through texel *centres*: an input of 0 reads the middle of
// the first texel and 1 the middle of the last, hence (c * (size - 1) + 0.5).
// Scaling by `size` alone is half a texel out at both ends -- nothing fails,
// the picture just comes back slightly flatter than the table says. The same
// half texel is what keeps a tap from reaching into the tile next door.
struct PhColorLutTaps
{
    float2 uvLow;
    float2 uvHigh;
    float blend;
};

PhColorLutTaps phColorLutTaps(float3 color, float3 grid)
{
    float size = grid.x;
    float3 c = saturate(color) * (size - 1.0);
    float sliceLow = min(floor(c.b), size - 2.0);
    float sliceHigh = sliceLow + 1.0;
    float2 inTile = (c.rg + 0.5) / size;

    float2 tileLow = float2(fmod(sliceLow, grid.y), floor(sliceLow / grid.y));
    float2 tileHigh = float2(fmod(sliceHigh, grid.y), floor(sliceHigh / grid.y));

    PhColorLutTaps taps;
    taps.uvLow = (tileLow + inTile) / grid.yz;
    taps.uvHigh = (tileHigh + inTile) / grid.yz;
    taps.blend = c.b - sliceLow;
    return taps;
}

#endif
