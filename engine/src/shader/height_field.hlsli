#ifndef PH_HEIGHT_FIELD_HLSLI
#define PH_HEIGHT_FIELD_HLSLI

// How far it is from the ground (PhHeightField). The one that includes this
// declares `fields`, which has them among the distances to meshes: half of the
// rectangle along x and z and how near the ground is at least, how many corners
// there are each way, then how high it is at each of them.

// As outOf(): `field` is where it begins, in steps of 16 bytes.
float4 outOfHeights(float field, float3 p, out float least)
{
    const uint at = (uint)field * 16;
    const float3 shape = asfloat(fields.Load3(at));
    const uint2 corners = fields.Load2(at + 16);

    const float2 cell = 2.0 * shape.xy / float2(corners - 1);
    const float2 within = clamp((p.xz + shape.xy) / cell, 0.0, float2(corners - 1));
    const uint2 low = min((uint2)within, corners - 2);
    const float2 t = within - float2(low);
    const uint row = corners.x * 4;
    const uint from = at + 32 + low.x * 4 + low.y * row;
    const float2 a = asfloat(fields.Load2(from));
    const float2 b = asfloat(fields.Load2(from + row));
    const float2 side = lerp(a, b, t.y);
    const float over = p.y - lerp(side.x, side.y, t.x);

    const float2 beyond = abs(p.xz) - shape.xy;
    const float2 outwards = float2(p.x < 0.0 ? -1 : 1, p.z < 0.0 ? -1 : 1);
    if (beyond.x > 0.0 || beyond.y > 0.0) {
        const float2 aside = max(beyond, 0.0);
        const float far = length(aside);
        const float3 way = float3(aside.x * outwards.x, max(over, 0.0), aside.y * outwards.y);
        const float away = length(way);
        least = max(far, over * shape.z);
        return float4(way / away, away);
    }
    const float2 steep = float2(side.y - side.x, lerp(b.x - a.x, b.y - a.y, t.x)) / cell;
    const float3 up = normalize(float3(-steep.x, 1.0, -steep.y));
    const float away = over * up.y;
    const float nearest = max(beyond.x, beyond.y);
    if (away < nearest) {
        least = nearest;
        return beyond.x > beyond.y ? float4(outwards.x, 0, 0, nearest)
                                   : float4(0, 0, outwards.y, nearest);
    }
    least = over > 0.0 ? over * shape.z : away;
    return float4(up, away);
}

#endif // PH_HEIGHT_FIELD_HLSLI
