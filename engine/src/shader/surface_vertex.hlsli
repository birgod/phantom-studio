#ifndef PH_SURFACE_VERTEX_HLSLI
#define PH_SURFACE_VERTEX_HLSLI

// Vertex stage shared by every built-in surface material (unlit / lit / PBR).
// Built plain, with PH_INSTANCED for the batched path, and with PH_PLACED for
// copies a compute shader placed.
//
// The unlit variant does not read worldPos or worldNormal, but it costs two
// interpolants to carry them and one shader to maintain instead of two.
//
// Another shader may include it with PH_SURFACE_OFFSET, having defined
//
//   float3 phSurfaceOffset(float3 position, float3 normal, float2 uv,
//                          float4 color, float4x4 model)
//
// how far a vertex moves, in the world, from what the outputs would be without.
// With PH_SURFACE_UV2 it is given one more, the second texture coordinates. Not
// in the plain form: that has no matrix from the world to the picture.
//
// With PH_SURFACE_OBJECT the outputs have the model matrix, too, for a fragment
// shader that asks where the thing it is on is; with PH_SURFACE_UV2 the mesh's
// second texture coordinates.

#include "laid_out.hlsli"

#if defined(PH_PLACED)
#include "placements.hlsli"

// Pairs, the second of each a placement; bound but not read where they are
// drawn as they lie.
#ifndef PH_PLACEMENT_ORDER_REG
#define PH_PLACEMENT_ORDER_REG t1
#endif
ByteAddressBuffer placementOrder : register(PH_PLACEMENT_ORDER_REG, space0);
#include "poses.hlsli"

cbuffer TransformBlock : register(b0, space1)
{
    float4x4 viewProjection;
    // x: in that order; y: the fragment shader takes vertex colours for a
    // display's signal rather than light; z, w: how they bend (phPose).
    uint4 placing;
};
#elif defined(PH_INSTANCED)
#define PH_MAX_INSTANCES 32

cbuffer TransformBlock : register(b0, space1)
{
    float4x4 viewProjection;
    float4x4 models[PH_MAX_INSTANCES];
};
#else
cbuffer TransformBlock : register(b0, space1)
{
    float4x4 mvp;
    float4x4 model;
};
#endif

struct Input
{
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 color : TEXCOORD2;
    float2 texCoord : TEXCOORD3;
#ifdef PH_SURFACE_UV2
    float2 secondTexCoord : TEXCOORD4;
#endif
#if defined(PH_INSTANCED) || defined(PH_PLACED)
    uint instanceId : SV_InstanceID;
#endif
#ifdef PH_PLACED
    uint vertexId : SV_VertexID;
#endif
};

struct Output
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 vertexColor : TEXCOORD3;
#ifdef PH_SURFACE_UV2
    float2 secondTexCoord : TEXCOORD8;
#endif
#ifdef PH_SURFACE_OFFSET
    float3 restPos : TEXCOORD4; // before it moved
#endif
#ifdef PH_SURFACE_OBJECT
    nointerpolation float4 modelX : TEXCOORD5; // its rows
    nointerpolation float4 modelY : TEXCOORD6;
    nointerpolation float4 modelZ : TEXCOORD7;
#endif
    float4 position : SV_Position;
};

Output main(Input input)
{
    Output output;

#if defined(PH_PLACED)
    const uint copy =
        placing.x != 0 ? placementOrder.Load(input.instanceId * 8 + 4) : input.instanceId;
    const Placement placement = placementOf(copy);
    if (!placement.shown) {
        output.worldPos = 0;
        output.worldNormal = 0;
        output.texCoord = 0;
        output.vertexColor = 0;
#ifdef PH_SURFACE_UV2
        output.secondTexCoord = 0;
#endif
#ifdef PH_SURFACE_OFFSET
        output.restPos = 0;
#endif
#ifdef PH_SURFACE_OBJECT
        output.modelX = 0;
        output.modelY = 0;
        output.modelZ = 0;
#endif
        output.position = kNowhere;
        return output;
    }
    const float4x4 model = placement.model;
    phPose(poses, placing.zw, copy, input.vertexId, input.position, input.normal);
#elif defined(PH_INSTANCED)
    float4x4 model = models[input.instanceId];
#endif

    float4 worldPos = mul(model, float4(input.position, 1.0));
    output.worldPos = worldPos.xyz;

    // Normal matrix = transpose(inverse(mat3(model))). Built from column cross
    // products so it stays independent of matrix-storage conventions.
    float3x3 m3 = (float3x3)model;
    float3 c0 = mul(m3, float3(1.0, 0.0, 0.0));
    float3 c1 = mul(m3, float3(0.0, 1.0, 0.0));
    float3 c2 = mul(m3, float3(0.0, 0.0, 1.0));
    float3 r0 = cross(c1, c2);
    float3 r1 = cross(c2, c0);
    float3 r2 = cross(c0, c1);
    float invDet = 1.0 / dot(c0, r0);
    float3 worldN =
        (r0 * input.normal.x + r1 * input.normal.y + r2 * input.normal.z) * invDet;
    output.worldNormal = normalize(worldN);

    output.texCoord = input.texCoord;
#ifdef PH_SURFACE_UV2
    output.secondTexCoord = input.secondTexCoord;
#endif
    output.vertexColor = input.color;
#ifdef PH_PLACED
    output.vertexColor *= placing.y != 0
        ? float4(pow(placement.color.rgb, 1.0 / 2.2), placement.color.a)
        : placement.color;
#endif
#ifdef PH_SURFACE_OFFSET
    output.restPos = worldPos.xyz;
    worldPos.xyz += phSurfaceOffset(worldPos.xyz, output.worldNormal,
                                    input.texCoord, output.vertexColor, model
#ifdef PH_SURFACE_UV2
                                    , input.secondTexCoord
#endif
                                    );
    output.worldPos = worldPos.xyz;
#endif
#ifdef PH_SURFACE_OBJECT
    output.modelX = model[0];
    output.modelY = model[1];
    output.modelZ = model[2];
#endif
#if defined(PH_INSTANCED) || defined(PH_PLACED)
    output.position = phIsLaidOut(viewProjection)
        ? phLaidOut(viewProjection, input.texCoord)
        : mul(viewProjection, worldPos);
#else
    output.position = phIsLaidOut(mvp)
        ? phLaidOut(mvp, input.texCoord)
        : mul(mvp, float4(input.position, 1.0));
#endif
    return output;
}

#endif // PH_SURFACE_VERTEX_HLSLI
