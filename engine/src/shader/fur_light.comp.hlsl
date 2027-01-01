// How much fur there is in the way of light that comes to a place in it, for one
// that hangs down over the body it grows on (PhFur). How far up in the fur a
// strand is says nothing there.
//
//   PH_FUR_LIGHT_CLEAR  a grid of cells with nothing in them
//   PH_FUR_LIGHT_FILL   how much of the strands is in each, and the body
//   PH_FUR_LIGHT_SUM    from each cell outwards, both ways along an axis
//   PH_FUR_LIGHT_SHOW   as two textures, to one way of each axis and the other
//
// All in metres of strand for each square metre across the way, which times how
// wide they are is how many of them the light meets.

cbuffer FurLight : register(b0, space2)
{
    float4 corner; // of the grid in the world, w: how large a cell is
    uint4 cells;   // w: the axis, or how many strands are taken
    uint4 counts;  // x: points of a strand
    float4 weighs; // x: of a metre of them, y: the body where one of them grows
};

// In whole numbers, to be added up by many at once.
static const float kFine = 16.0;
static const float kShown = 1.0 / 16.0; // a half has no more than 65504

uint cellOf(int3 at) { return (uint(at.z) * cells.y + uint(at.y)) * cells.x + uint(at.x); }

#ifdef PH_FUR_LIGHT_CLEAR

RWByteAddressBuffer dense : register(u0, space1);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint at = id.x + id.y * 64 * 1024;
    if (at < cells.x * cells.y * cells.z)
        dense.Store(at * 4, 0);
}

#endif
#ifdef PH_FUR_LIGHT_FILL

ByteAddressBuffer points : register(t0, space0);
ByteAddressBuffer strands : register(t1, space0);
RWByteAddressBuffer dense : register(u0, space1);

void add(float3 at, float much)
{
    const int3 cell = (int3)floor((at - corner.xyz) / corner.w);
    if (all(cell >= 0) && all(cell < (int3)cells.xyz))
        dense.InterlockedAdd(cellOf(cell) * 4, (uint)(much * kFine + 0.5));
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= cells.w)
        return;
    const float4 skin = asfloat(strands.Load4(id.x * 32));
    float3 last = asfloat(points.Load3(id.x * counts.x * 16));
    // Below the skin, for what lies on it not to be in it.
    add(last - skin.xyz * (2.0 * corner.w), weighs.y);
    if (!(skin.w > 0.0))
        return;
    for (uint i = 1; i < counts.x; ++i) {
        const float3 at = asfloat(points.Load3((id.x * counts.x + i) * 16));
        add(0.5 * (at + last), length(at - last) * weighs.x);
        last = at;
    }
}

#endif
#ifdef PH_FUR_LIGHT_SUM

ByteAddressBuffer dense : register(t0, space0);
// Of each cell three pairs of halves, one for each axis.
RWByteAddressBuffer sums : register(u0, space1);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint axis = cells.w, second = (axis + 1) % 3, third = (axis + 2) % 3;
    if (id.x >= cells[second] * cells[third])
        return;
    int3 at = 0;
    at[second] = id.x % cells[second];
    at[third] = id.x / cells[second];
    const int count = cells[axis];
    float much[64], behind[64];
    float sum = 0.0;
    int i;
    for (i = 0; i < count; ++i) {
        at[axis] = i;
        much[i] = dense.Load(cellOf(at) * 4) * (kShown / kFine);
        // Of its own the half.
        behind[i] = sum + 0.5 * much[i];
        sum += much[i];
    }
    sum = 0.0;
    for (i = count - 1; i >= 0; --i) {
        at[axis] = i;
        const float ahead = sum + 0.5 * much[i];
        sum += much[i];
        sums.Store((cellOf(at) * 3 + axis) * 4,
                   f32tof16(min(ahead, 65000.0)) | (f32tof16(min(behind[i], 65000.0)) << 16));
    }
}

#endif
#ifdef PH_FUR_LIGHT_SHOW

ByteAddressBuffer sums : register(t0, space0);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> ahead : register(u0, space1);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> behind : register(u1, space1);

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id >= cells.xyz))
        return;
    const uint3 both = sums.Load3(cellOf(id) * 12);
    ahead[id] = float4(f16tof32(both), 1.0);
    behind[id] = float4(f16tof32(both >> 16), 1.0);
}

#endif
