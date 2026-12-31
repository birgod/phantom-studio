// The fog over a view's opaque part, before anything that blends over it.
// Premultiplied.

#define PH_FOG_REG b1
#define PH_FOG_SPACE space3
#include "fog.hlsli"
#include "fog_rays.hlsli"

// Metres along the view, 0 for nothing (PhSceneDepth).
Texture2D sceneDepth : register(t0, space2);
SamplerState sceneDepthSampler : register(s0, space2);

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    const float metres = sceneDepth.Load(int3(input.position.xy, 0)).r;
    const Ray ray = rayAt(input.position.xy);
    const float cover = metres > 0.0
        ? phFogCover(ray.from, ray.way, metres * ray.metresAhead)
        : phFogCover(ray.from, ray.way, 1e6) * rayFog.x;
    return float4(phFogLight(ray.way) * cover, cover);
}
