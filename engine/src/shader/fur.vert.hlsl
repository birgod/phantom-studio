// The strands of a fur as bands that face the eye, an instance each of two
// vertices a point (PhFur). Plain for a picture; with PH_FUR_DEPTH for a depth
// map, a light's or a view's; with PH_FUR_MOTION for how far each point came
// in the picture.

ByteAddressBuffer points : register(t0, space0);
ByteAddressBuffer strands : register(t1, space0);
#ifdef PH_FUR_MOTION
ByteAddressBuffer pointsBefore : register(t2, space0);
#endif

#if !defined(PH_FUR_DEPTH) && !defined(PH_FUR_MOTION)
// The surface's transform block comes first (PhSurfaceMaterial3dResource). ⚠️ It
// has to be read: for Metal the buffers are counted from those that are.
cbuffer TransformBlock : register(b0, space1)
{
    float4x4 mvp;
    float4x4 model;
};
#define PH_FUR_VIEW_REG b1
#else
#define PH_FUR_VIEW_REG b0
#endif

cbuffer FurView : register(PH_FUR_VIEW_REG, space1)
{
    float4x4 viewProjection;
    float4 eye;     // xyz; w: 0 for the way to it, which is all there is of it
    float4 picture; // x: pixels that a metre is at a depth of 1, y: pixels a
                    // strand is wide at least, z: how many strands there are,
                    // w: points of each
    float4 widths;  // x: metres at the skin, y: and at the tip, of that, z: times that
                    // at least, for those that are not drawn at all, w: points
                    // from one that is drawn to the next
#ifdef PH_FUR_MOTION
    float4x4 before;
    float4 metres;
#endif
};

struct Output
{
#if defined(PH_FUR_MOTION)
    float3 isAt : TEXCOORD0; // mesh_motion.frag.hlsl
    float3 wasAt : TEXCOORD1;
    float metres : TEXCOORD2;
#elif !defined(PH_FUR_DEPTH)
    // Few: for so many points it is these that take the time.
    float4 place : TEXCOORD0; // in the world, w: across it, -1 to 1
    float4 way : TEXCOORD1;   // along it, and how far up in the fur it is
    float along : TEXCOORD2;
    // The way the skin faces, its colour, half as bright and for a display, and
    // how long it is.
    nointerpolation uint3 own : TEXCOORD3;
#endif
    float4 position : SV_Position;
};

// A direction as its place on an octahedron laid flat.
uint packedWay(float3 way)
{
    way /= abs(way.x) + abs(way.y) + abs(way.z);
    float2 at = way.z >= 0.0 ? way.xy
                             : (1.0 - abs(way.yx)) * float2(way.x >= 0.0 ? 1.0 : -1.0,
                                                            way.y >= 0.0 ? 1.0 : -1.0);
    const uint2 bits = (uint2)((at * 0.5 + 0.5) * 65535.0 + 0.5);
    return bits.x | (bits.y << 16);
}

float4 pointAt(uint strand, uint i)
{
    return asfloat(points.Load4((strand * (uint)picture.w + i) * 16));
}

Output main(uint vertexId : SV_VertexID, uint strand : SV_InstanceID)
{
    Output output = (Output)0;
    // Nowhere, in any depth.
    output.position = float4(2.0, 2.0, 2.0, 1.0);

    const float4 skin = asfloat(strands.Load4(strand * 32));
    if (!(skin.w > 0.0))
        return output;
    const uint count = (uint)picture.w;
    // Every so many of them, and the last.
    const uint i = min(vertexId / 2 * (uint)widths.w, count - 1);
    const float across = (vertexId & 1) != 0 ? 1.0 : -1.0;

    // One thinner than that would come and go between the samples. Fewer of them
    // are drawn then, and those as much wider: together they hide as much.
    const float depth = abs(mul(viewProjection, float4(pointAt(strand, count / 2).xyz, 1.0)).w);
    const float pixels = widths.x * picture.x / max(depth, 1e-6);
    const float wider = max(picture.y / max(pixels, 1e-9), widths.z);
    if ((strand + 0.5) * wider > picture.z)
        return output;

    const float4 here = pointAt(strand, i);
    const float3 way = pointAt(strand, min(i + 1, count - 1)).xyz -
                       pointAt(strand, max(i, 1u) - 1).xyz;
    const float3 sight = eye.w != 0.0 ? eye.xyz - here.xyz : eye.xyz;
    const float3 aside = cross(way, sight);
    const float along = i / (count - 1.0);
    // Nor does it get thinner than that towards its tip, where it would fall
    // apart: each ends somewhere else, and there are as many fewer.
    float much = wider * lerp(1.0, widths.y, along);
    const float least = picture.y / max(pixels, 1e-9);
    if (much < least)
        much = much > least * frac(asfloat(strands.Load(strand * 32 + 20)) * 89.13) ? least : 0.0;
    const float half_ = 0.5 * widths.x * much;
    const float3 off = aside * (across * half_ / max(length(aside), 1e-12));
    const float4 world = float4(here.xyz + off, 1.0);
#if !defined(PH_FUR_DEPTH) && !defined(PH_FUR_MOTION)
    output.position = mul(mvp, world);
#else
    output.position = mul(viewProjection, world);
#endif
#if defined(PH_FUR_MOTION)
    const float3 was = asfloat(pointsBefore.Load3((strand * count + i) * 16));
    output.isAt = output.position.xyw;
    output.wasAt = mul(before, float4(was + off, 1.0)).xyw;
    output.metres = dot(metres, world);
#elif !defined(PH_FUR_DEPTH)
    output.place = float4(world.xyz, across);
    output.way = float4(way / max(length(way), 1e-12), here.w);
    output.along = along;
    output.own = uint3(packedWay(skin.xyz), strands.Load(strand * 32 + 16), asuint(skin.w));
#endif
    return output;
}
