#include "laid_out.hlsli"

static const int MAX_PROJECTORS = 4;

cbuffer ProjectorTransformBlock : register(b0, space1)
{
    float4x4 mvp;
    float4x4 model;
    float4x4 projectorViewProjection[MAX_PROJECTORS];
};

struct Input
{
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 color : TEXCOORD2;
    float2 texCoord : TEXCOORD3;
};

struct Output
{
    float4 projectorClip[MAX_PROJECTORS] : TEXCOORD0;
    float3 worldPosition : TEXCOORD4;
    float3 worldNormal : TEXCOORD5;
    float4 position : SV_Position;
};

Output main(Input input)
{
    float4 localPosition = float4(input.position, 1.0);
    float4 worldPosition = mul(model, localPosition);

    Output output;
    [unroll]
    for (int i = 0; i < MAX_PROJECTORS; ++i)
        output.projectorClip[i] = mul(projectorViewProjection[i], worldPosition);
    output.worldPosition = worldPosition.xyz;
    output.worldNormal = mul((float3x3)model, input.normal);
    output.position = phIsLaidOut(mvp) ? phLaidOut(mvp, input.texCoord)
                                       : mul(mvp, localPosition);
    return output;
}
