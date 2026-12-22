#include "color2d.hlsli"

// The texture is coverage, not a picture: only the fill colour is converted.
Texture2D distanceField : register(t0, space2);
SamplerState distanceSampler : register(s0, space2);

cbuffer TintBlock : register(b0, space3)
{
    float4 tint;
    float4 params; // x: fade gamma, y: distance field available
};

struct Input
{
    float2 texCoord : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    if (params.y < 0.5)
        discard;
    float coverage = distanceField.Sample(distanceSampler, input.texCoord).r;
    float feather = pow(smoothstep(0.0, 1.0, coverage),
                        max(params.x, 0.01));
    float alpha = tint.a * feather;
    if (alpha < 0.001)
        discard;
    return phBlendOutput(float4(phColorToTarget(tint.rgb), alpha));
}
