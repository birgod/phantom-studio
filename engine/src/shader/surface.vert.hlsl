// Vertex stage shared by every built-in surface material (unlit / lit / PBR).
// Built plain, with PH_INSTANCED for the batched path, and with PH_PLACED for
// copies a compute shader placed.
//
// The unlit variant does not read worldPos or worldNormal, but it costs two
// interpolants to carry them and one shader to maintain instead of two.

#if defined(PH_PLACED)
#include "placements.hlsli"

// Pairs, the second of each a placement; bound but not read where they are
// drawn as they lie.
ByteAddressBuffer placementOrder : register(t1, space0);

cbuffer TransformBlock : register(b0, space1)
{
    float4x4 viewProjection;
    // x: in that order; y: the fragment shader takes vertex colours for a
    // display's signal rather than light.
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
#if defined(PH_INSTANCED) || defined(PH_PLACED)
    uint instanceId : SV_InstanceID;
#endif
};

struct Output
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 vertexColor : TEXCOORD3;
    float4 position : SV_Position;
};

Output main(Input input)
{
    Output output;

#if defined(PH_PLACED)
    const Placement placement = placementOf(
        placing.x != 0 ? placementOrder.Load(input.instanceId * 8 + 4) : input.instanceId);
    if (!placement.shown) {
        output.worldPos = 0;
        output.worldNormal = 0;
        output.texCoord = 0;
        output.vertexColor = 0;
        output.position = kNowhere;
        return output;
    }
    const float4x4 model = placement.model;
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
    output.vertexColor = input.color;
#ifdef PH_PLACED
    output.vertexColor *= placing.y != 0
        ? float4(pow(placement.color.rgb, 1.0 / 2.2), placement.color.a)
        : placement.color;
#endif
#if defined(PH_INSTANCED) || defined(PH_PLACED)
    output.position = mul(viewProjection, worldPos);
#else
    output.position = mul(mvp, float4(input.position, 1.0));
#endif
    return output;
}
