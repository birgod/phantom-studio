#ifndef PH_VOLUME_BOX_HLSLI
#define PH_VOLUME_BOX_HLSLI

// The box a volume is in: its middle is 0, and `half` are half its sides.

// Where a line is in it, from and to; not at all where that is backwards.
float2 inBox(float3 start, float3 along, float3 half)
{
    const float3 slope = float3(abs(along.x) < 1e-7 ? 1e-7 : along.x,
                                abs(along.y) < 1e-7 ? 1e-7 : along.y,
                                abs(along.z) < 1e-7 ? 1e-7 : along.z);
    const float3 a = (-half - start) / slope;
    const float3 b = (half - start) / slope;
    const float3 near = min(a, b), far = max(a, b);
    return float2(max(near.x, max(near.y, near.z)), min(far.x, min(far.y, far.z)));
}

// What is left of the smoke within `edge` metres of a side, for it not to end
// there all at once.
float byTheEdge(float3 at, float3 half, float edge)
{
    if (edge <= 0.0)
        return 1.0;
    const float3 off = saturate((half - abs(at)) / edge);
    // Steeply: of thick smoke a tenth still hides all.
    const float3 soft = off * off * off;
    return soft.x * soft.y * soft.z;
}

#endif // PH_VOLUME_BOX_HLSLI
