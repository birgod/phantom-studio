#ifndef PH_DISTANCE_FIELD_HLSLI
#define PH_DISTANCE_FIELD_HLSLI

// How far it is from a mesh (PhDistanceField). The one that includes this
// declares `fields`: one after the other, each its first corner and the size of
// a cell, how many corners there are, then what is at each of them.

struct FieldPlace
{
    float3 nearest; // on the surface
    float3 way;     // out of it
    float away;     // how far out it is, below 0 inside; near enough beyond the grid
    float least;    // no nearer than this
};

// `field`: where it begins, in steps of 16 bytes; `p` in the mesh's own frame.
FieldPlace fieldAt(float field, float3 p)
{
    const uint at = (uint)field * 16;
    const float4 first = asfloat(fields.Load4(at));
    const uint3 corners = fields.Load3(at + 16);

    const float3 place = (p - first.xyz) / first.w;
    const float3 within = clamp(place, 0.0, float3(corners - 1));
    const uint3 low = min((uint3)within, corners - 2);
    const float3 t = within - float3(low);
    const uint row = corners.x * 4, slice = row * corners.y;
    const uint from = at + 32 + low.x * 4 + low.y * row + low.z * slice;
    // Along x in pairs: y and z near, y far, z far, both far.
    const float2 a = asfloat(fields.Load2(from));
    const float2 b = asfloat(fields.Load2(from + row));
    const float2 c = asfloat(fields.Load2(from + slice));
    const float2 d = asfloat(fields.Load2(from + slice + row));
    const float4 left = float4(a.x, b.x, c.x, d.x);
    const float4 right = float4(a.y, b.y, c.y, d.y);
    const float4 between = lerp(left, right, t.x);
    const float2 nearFar = lerp(between.xz, between.yw, t.y);
    const float value = lerp(nearFar.x, nearFar.y, t.z);
    const float4 slope = right - left;
    const float2 rise = between.yw - between.xz;
    const float3 gradient = float3(lerp(lerp(slope.x, slope.y, t.y), lerp(slope.z, slope.w, t.y), t.z),
                                   lerp(rise.x, rise.y, t.z), nearFar.y - nearFar.x);

    FieldPlace found;
    const float steep = length(gradient);
    found.way = steep > 0.0 ? gradient / steep : float3(0, 1, 0);
    found.nearest = first.xyz + within * first.w - found.way * value;
    found.away = found.least = value;
    // Outside of the grid the mesh is a cell away from its side at least.
    const float beyond = length(place - within) * first.w;
    if (beyond > 0.0) {
        const float3 out_ = p - found.nearest;
        const float far = length(out_);
        found.way = far > 0.0 ? out_ / far : found.way;
        found.away = far;
        found.least = max(beyond + first.w, value - beyond);
    }
    return found;
}

#endif // PH_DISTANCE_FIELD_HLSLI
