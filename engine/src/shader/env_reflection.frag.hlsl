// Specular prefilter: each mip level holds the environment as a surface of one
// roughness would reflect it, convolved with that roughness's GGX lobe. A
// material then reads its reflection with a single sample at a mip chosen by
// its roughness.
//
// This is the prefiltered half of the split-sum approximation. The other half,
// the BRDF response, is the analytic phEnvBRDFApprox in brdf.hlsli rather than
// a lookup table, so there is no second texture to generate or bind.
//
// The lobe is walked in few steps, so each reads the gathered light (env_gather)
// from the mip level whose texels are as large as the step: a small sun is then
// spread over the lobe, rather than hit by one sample in thousands.

#include "brdf.hlsli"
#include "environment.hlsli"

Texture2D lightMap : register(t0, space2);
SamplerState lightSmp : register(s0, space2);

cbuffer EnvBlock : register(b0, space3)
{
    float4 params; // xy=texels across and down the gathered light,
                   // z=roughness, w=sampleCount
    float4 source; // y=the mip level as fine as the map written here
};

// The light from a direction, averaged over so much sky (steradians) around it.
float3 lightFrom(float3 dir, float sky)
{
    float2 uv = phEnvEquirectangularUv(dir);
    // A texel's own share, which shrinks towards the poles.
    float texel = 2.0 * PH_ENV_PI * PH_ENV_PI / (params.x * params.y) *
                  max(sqrt(saturate(1.0 - dir.y * dir.y)), 1.0 / params.y);
    float level = max(0.5 * log2(max(sky / texel, 1.0)), source.y);
    return lightMap.SampleLevel(lightSmp, uv, level).rgb;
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
    float roughness = params.z;
    uint sampleCount = (uint)max(params.w, 1.0);

    float3 N = normalize(phEnvEquirectangularDirection(input.uv));
    // A mirror's lobe is one direction, too narrow for the sums below to hold.
    if (roughness <= 0.0)
        return float4(lightFrom(N, 0.0), 1.0);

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

        // How thickly the samples lie here, seen head-on: D / 4.
        float density = phDistributionGGX(saturate(dot(N, H)), alpha) / 4.0;
        // Each reads twice the sky that is its own, so that they overlap.
        color += lightFrom(L, 2.0 / (sampleCount * max(density, 1e-6))) * NdotL;
        weight += NdotL;
    }

    if (weight <= 0.0)
    {
        // Every sample landed below the horizon: just read the reflected
        // direction.
        return float4(lightFrom(N, 0.0), 1.0);
    }

    return float4(color / weight, 1.0);
}
