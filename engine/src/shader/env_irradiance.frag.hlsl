// Diffuse irradiance: for each direction, the cosine-weighted average of every
// direction in the hemisphere around it. A Lambertian surface facing that way
// reflects exactly this, so the lighting loop gets one texture fetch instead of
// an integral.
//
// Rasterized into a small equirectangular map. It is smooth by construction --
// the convolution throws away all the detail -- so a low resolution costs
// nothing in quality and makes the sum below affordable.
//
// The sum is over the texels of the gathered light (env_gather), each one once,
// rather than over a walk of the hemisphere, whose steps would count some of
// them twice and others not at all.

#include "environment.hlsli"

Texture2D lightMap : register(t0, space2);
SamplerState lightSmp : register(s0, space2);

cbuffer EnvBlock : register(b0, space3)
{
    float4 params; // xy=texels across and down the gathered light
    float4 source;
};

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    float3 N = normalize(phEnvEquirectangularDirection(input.uv));
    int columns = (int)params.x;
    int rows = (int)params.y;

    float3 irradiance = (float3)0.0;
    float weight = 0.0;
    for (int y = 0; y < rows; ++y)
    {
        float v = (y + 0.5) / rows;
        // As much sky as a texel of this row stands for.
        float sky = sin(v * PH_ENV_PI);
        for (int x = 0; x < columns; ++x)
        {
            float2 uv = float2((x + 0.5) / columns, v);
            float facing = dot(N, phEnvEquirectangularDirection(uv));
            if (facing <= 0.0)
                continue;
            // cos is Lambert's law.
            irradiance += lightMap.SampleLevel(lightSmp, uv, 0).rgb * (facing * sky);
            weight += facing * sky;
        }
    }
    return float4(irradiance / max(weight, 1e-4), 1.0);
}
