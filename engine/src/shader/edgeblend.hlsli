#ifndef PH_EDGEBLEND_HLSLI
#define PH_EDGEBLEND_HLSLI

// Soft-edge blending for overlapping projection. Two places need this ramp --
// the output compositor and the 2D renderer -- and they must agree exactly: the
// whole premise is that two overlapping projectors sum to uniform brightness,
// which stops being true the moment the two curves differ.

// Intensity ramp from a single edge. `dist` is the distance from the outer edge
// (0 at the edge, 1 at `width` inward). A symmetric S-gain is used instead of a
// bare pow so that: (a) the slope is zero at both ends -> no Mach-band line at
// the blend boundary, and (b) f(t) + f(1-t) == 1, so two overlapping projectors
// (one ramping t, the other 1-t) sum to a uniform brightness with no seam.
float phEdgeFactor(float dist, float width, float gamma)
{
    if (width <= 0.0)
        return 1.0;
    float t = saturate(dist / width);
    return (t < 0.5) ? 0.5 * pow(2.0 * t, gamma)
                     : 1.0 - 0.5 * pow(2.0 * (1.0 - t), gamma);
}

// All four edges combined. `coord` is 0..1 across the blended image. The corner
// is the product of two ramps, which still sums to one against the matching
// corner of the neighbouring projection.
float phEdgeBlend(float2 coord, float4 widths, float4 gammas)
{
    float fl = phEdgeFactor(coord.x, widths.x, gammas.x);
    float fr = phEdgeFactor(1.0 - coord.x, widths.y, gammas.y);
    float ft = phEdgeFactor(coord.y, widths.z, gammas.z);
    float fb = phEdgeFactor(1.0 - coord.y, widths.w, gammas.w);
    return fl * fr * ft * fb;
}

#endif
