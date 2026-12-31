// Draws the environment behind the scene.
//
// A fullscreen pass rather than a mesh: the ray for each pixel comes from the
// inverse view-projection, so there is no sphere to tessellate and no seam
// where its poles would be.

#include "environment.hlsli"

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer SkyboxBlock : register(b0, space3)
{
    float4x4 inverseViewProjection;
    float4 cameraPos;  // xyz=camera world position
    float4 tint;       // rgb=tint
    float4 params;     // x=intensity, y=layout, z=rotation (radians),
                       // w=1 when the source holds linear light already
};

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    // uv has its origin top-left; clip space has +Y up.
    float2 ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);

    // Unproject the far plane and subtract the eye: an environment is
    // infinitely far away, so only the direction matters.
    float4 farPoint = mul(inverseViewProjection, float4(ndc, 1.0, 1.0));
    float3 dir = normalize(farPoint.xyz / farPoint.w - cameraPos.xyz);

    float2 uv = phEnvDirectionToUv(phEnvRotateAboutY(dir, params.z), (int)params.y, sourceMap);
    float3 color = sourceMap.SampleLevel(sourceSmp, uv, 0).rgb;

    // The source is authored in display space; the target is linear HDR. A
    // float source (an HDR picture, a render texture) is linear light already.
    if (params.w < 0.5)
        color = pow(max(color, 0.0), (float3)2.2);
    color *= tint.rgb * params.x;
    return float4(color, 1.0);
}
