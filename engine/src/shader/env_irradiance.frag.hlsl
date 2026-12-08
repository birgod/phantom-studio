// Diffuse irradiance: for each direction, the cosine-weighted average of every
// direction in the hemisphere around it. A Lambertian surface facing that way
// reflects exactly this, so the lighting loop gets one texture fetch instead of
// an integral.
//
// Rasterized into a small equirectangular map. It is smooth by construction --
// the convolution throws away all the detail -- so a low resolution costs
// nothing in quality and makes the sampling below affordable.

#include "environment.hlsli"

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer EnvBlock : register(b0, space3)
{
    float4 params; // x=layout, y=rotation (radians), z=sample step (radians)
    float4 source; // x=1 when the source holds linear light already
};

// The source as linear light: a picture for display decodes, a float one (an
// HDR picture, a render texture) already is.
float3 sourceLight(float2 uv)
{
    float3 sampled = sourceMap.SampleLevel(sourceSmp, uv, 0).rgb;
    return source.x > 0.5 ? max(sampled, 0.0) : pow(max(sampled, 0.0), (float3)2.2);
}

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    int layout = (int)params.x;
    float rotation = params.y;
    float step = params.z;

    float3 N = normalize(phEnvEquirectangularDirection(input.uv));

    // An orthonormal basis around N to walk the hemisphere in.
    float3 up = abs(N.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 right = normalize(cross(up, N));
    up = cross(N, right);

    float3 irradiance = (float3)0.0;
    float weight = 0.0;

    for (float phi = 0.0; phi < 2.0 * PH_ENV_PI; phi += step)
    {
        for (float theta = 0.0; theta < 0.5 * PH_ENV_PI; theta += step)
        {
            float sinTheta = sin(theta);
            float cosTheta = cos(theta);
            float3 tangent =
                float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);
            float3 dir = tangent.x * right + tangent.y * up + tangent.z * N;

            float2 uv = phEnvDirectionToUv(phEnvRotateAboutY(dir, rotation), layout);
            // sin weights the solid angle of the ring, cos is Lambert's law.
            // Linear light: averaging display-encoded values would weight
            // the bright parts wrongly and come out too dark.
            float3 radiance = sourceLight(uv);
            irradiance += radiance * cosTheta * sinTheta;
            weight += cosTheta * sinTheta;
        }
    }

    return float4(irradiance / max(weight, 1e-4), 1.0);
}
