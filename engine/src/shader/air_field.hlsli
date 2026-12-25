#ifndef PH_AIR_FIELD_HLSLI
#define PH_AIR_FIELD_HLSLI

// How fast the air of a volume goes (PhVolumeFlow), as air_field.comp.hlsl
// writes it. The one that includes this declares `fields`, in which it begins
// with the middle of its first cell, how large a cell is and how many there
// are; then two halves and one for each, x first, then y.

// `field`: where it begins, in steps of 16 bytes; `p` in the volume's own
// frame. In metres a second there; past the last middles as at them.
float3 airAt(float field, float3 p)
{
    const uint at = (uint)field * 16;
    const float4 first = asfloat(fields.Load4(at));
    const uint3 cells = fields.Load3(at + 16);
    const float3 within = clamp((p - first.xyz) / first.w, 0.0, float3(cells - 1));
    const uint3 low = min((uint3)within, max(cells, 2) - 2);
    const float3 t = within - float3(low);
    const uint3 high = min(low + 1, cells - 1);
    float3 sum = 0;
    for (uint i = 0; i < 4; ++i) {
        const uint y = (i & 1) ? high.y : low.y, z = (i & 2) ? high.z : low.z;
        const uint row = at + 32 + 8 * cells.x * (y + cells.y * z);
        const uint2 a = fields.Load2(row + 8 * low.x), b = fields.Load2(row + 8 * high.x);
        const float3 left = f16tof32(uint3(a.x, a.x >> 16, a.y));
        const float3 right = f16tof32(uint3(b.x, b.x >> 16, b.y));
        sum += lerp(left, right, t.x) * ((i & 1) ? t.y : 1.0 - t.y) * ((i & 2) ? t.z : 1.0 - t.z);
    }
    return sum;
}

#endif // PH_AIR_FIELD_HLSLI
