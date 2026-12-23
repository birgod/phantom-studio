// Many copies of a mesh drawn at once (PhMeshPlacements): the vertex shader's
// first storage buffer, after the textures of one that reads any.

#ifndef PH_PLACEMENTS_REG
#define PH_PLACEMENTS_REG t0
#endif
ByteAddressBuffer placements : register(PH_PLACEMENTS_REG, space0);

struct Placement
{
    float4x4 model;
    float4 color; // linear light
    bool shown;
};

Placement placementOf(uint index)
{
    const uint at = index * 64;
    const float4 x = asfloat(placements.Load4(at));
    const float4 y = asfloat(placements.Load4(at + 16));
    const float4 z = asfloat(placements.Load4(at + 32));
    Placement placement;
    placement.model = float4x4(x, y, z, float4(0.0, 0.0, 0.0, 1.0));
    placement.color = asfloat(placements.Load4(at + 48));
    placement.shown = any(x.xyz != 0.0) || any(y.xyz != 0.0) || any(z.xyz != 0.0);
    return placement;
}

// Outside every clip plane.
static const float4 kNowhere = float4(2.0, 2.0, 2.0, 1.0);
