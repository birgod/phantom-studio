// Specular prefilter: each mip level holds the environment as a surface of one
// roughness would reflect it, convolved with that roughness's GGX lobe. A
// material then reads its reflection with a single sample at a mip chosen by
// its roughness.
//
// This is the prefiltered half of the split-sum approximation. The other half,
// the BRDF response, is the analytic phEnvBRDFApprox in brdf.hlsli rather than
// a lookup table, so there is no second texture to generate or bind.

#include "brdf.hlsli"
#include "environment.hlsli"

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer EnvBlock : register(b0, space3)
{
    float4 params; // x=layout, y=rotation (radians), z=roughness, w=sampleCount
    float4 source; // x=1 when the source holds linear light already
};

// The source as linear light, as in the irradiance pass.
float3 sourceLight(float2 uv)
{
    float3 sampled = sourceMap.SampleLevel(sourceSmp, uv, 0).rgb;
    return source.x > 0.5 ? max(sampled, 0.0) : pow(max(sampled, 0.0), (float3)2.2);
}

struct Input
{
    float2 uv : TEXCOORD0;
};

// Van der Corput radical inverse: the second dimension of a Hammersley set.
float phRadicalInverse(uint bits)
{
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10;
}

// A half-vector drawn from the GGX distribution, so the samples land where the
// lobe actually has energy instead of being spread over the hemisphere.
float3 phImportanceSampleGGX(float2 xi, float3 N, float alpha)
{
    float phi = 2.0 * PH_ENV_PI * xi.x;
    float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (alpha * alpha - 1.0) * xi.y));
    float sinTheta = sqrt(max(1.0 - cosTheta * cosTheta, 0.0));

    float3 h = float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);

    float3 up = abs(N.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    float3 tangentX = normalize(cross(up, N));
    float3 tangentY = cross(N, tangentX);
    return normalize(tangentX * h.x + tangentY * h.y + N * h.z);
}

float4 main(Input input) : SV_Target
{
    int layout = (int)params.x;
    float rotation = params.y;
    float roughness = params.z;
    uint sampleCount = (uint)max(params.w, 1.0);

    float3 N = normalize(phEnvEquirectangularDirection(input.uv));
    // The prefilter cannot know the view direction, so it assumes the surface is
    // seen head-on: V = R = N. This is the standard concession -- it costs the
    // stretched reflection at grazing angles and buys a map that every view can
    // share.
    float3 V = N;

    float alpha = max(roughness * roughness, 1e-4);

    float3 color = (float3)0.0;
    float weight = 0.0;

    for (uint i = 0u; i < sampleCount; ++i)
    {
        float2 xi = float2(float(i) / float(sampleCount), phRadicalInverse(i));
        float3 H = phImportanceSampleGGX(xi, N, alpha);
        float3 L = normalize(2.0 * dot(V, H) * H - V);

        float NdotL = dot(N, L);
        if (NdotL <= 0.0)
            continue;

        float2 uv = phEnvDirectionToUv(phEnvRotateAboutY(L, rotation), layout);
        // Linear light, as in the irradiance pass.
        color += sourceLight(uv) * NdotL;
        weight += NdotL;
    }

    if (weight <= 0.0)
    {
        // Mirror-smooth, or every sample landed below the horizon: just read the
        // reflected direction.
        float2 uv = phEnvDirectionToUv(phEnvRotateAboutY(N, rotation), layout);
        return float4(sourceLight(uv), 1.0);
    }

    return float4(color / weight, 1.0);
}
