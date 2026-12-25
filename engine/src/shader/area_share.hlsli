#ifndef PH_AREA_SHARE_HLSLI
#define PH_AREA_SHARE_HLSLI

// Where something works that has an area of its own: a force on particles or
// an effector of copies (PhFalloff). 0 is everywhere, 1 a sphere and 2 a box,
// `halfSize` half the way through it. 3 to 5 grow along X, Y or Z, from half
// their size before the middle to as far behind it.

// How far out `p`, in the area's own frame, is: 0 in the middle, 1 at the edge.
// Along an axis 1 at the beginning and 0 at the end, less than that behind it.
float areaOut(float3 p, float3 halfSize, uint area)
{
    if (area > 2)
        return 0.5 - 0.5 * p[area - 3] / halfSize[area - 3];
    const float3 q = abs(p) / halfSize;
    return area == 0 ? 0.0 : area == 1 ? length(q) : max(q.x, max(q.y, q.z));
}

// How much of its strength gets that far out, 0 to 1. `falloff`: how much of
// the way from the edge to the middle it takes to come to all of it. `how`: 1,
// it works round the area in place of in it; 2, over that way it goes by the
// curve at `at` of `entries`, PhFalloff::Samples of it.
float areaShare(float far, uint area, float falloff, uint how, ByteAddressBuffer entries, uint at)
{
    if (area == 0)
        return 1.0;
    const float way = falloff > 0.0 ? saturate((1.0 - far) / falloff) : far <= 1.0 ? 1.0 : 0.0;
    float share = smoothstep(0.0, 1.0, way);
    if ((how & 2) != 0) {
        const float place = way * 63.0;
        const uint from = min((uint)place, 62);
        const float2 ends = asfloat(entries.Load2(at + from * 4));
        // Nothing before the edge, whatever the curve begins with.
        share = far <= 1.0 ? lerp(ends.x, ends.y, place - (float)from) : 0.0;
    }
    return (how & 1) != 0 ? 1.0 - share : share;
}

#endif // PH_AREA_SHARE_HLSLI
