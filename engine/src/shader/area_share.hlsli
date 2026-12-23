#ifndef PH_AREA_SHARE_HLSLI
#define PH_AREA_SHARE_HLSLI

// Where something works that has an area of its own: a force on particles
// (PhParticleForceArea), an effector of copies (PhCopyEffectorArea). 0 is
// everywhere, 1 a sphere and 2 a box, `halfSize` half the way through it.

// How far out `p`, in the area's own frame, is: 0 in the middle, 1 at the edge.
float areaOut(float3 p, float3 halfSize, uint area)
{
    const float3 q = abs(p) / halfSize;
    return area == 0 ? 0.0 : area == 1 ? length(q) : max(q.x, max(q.y, q.z));
}

// How much of its strength gets that far out, 0 to 1. `falloff`: how much of
// the way from the edge to the middle it takes to come to all of it. `outside`:
// it works round the area in place of in it.
float areaShare(float far, uint area, float falloff, bool outside)
{
    if (area == 0)
        return 1.0;
    const float share = falloff > 0.0 ? smoothstep(0.0, 1.0, saturate((1.0 - far) / falloff))
                                      : far <= 1.0 ? 1.0 : 0.0;
    return outside ? 1.0 - share : share;
}

#endif // PH_AREA_SHARE_HLSLI
