#ifndef PH_LIGHTING_HLSLI
#define PH_LIGHTING_HLSLI

// Scene lighting, shared by every built-in surface shader.
// Must match PhLightUniformBlock in PhLighting3d.hpp (std140, 544 bytes).

#define PH_MAX_LIGHTS 8

#define PH_LIGHT_DIRECTIONAL 0
#define PH_LIGHT_POINT 1
#define PH_LIGHT_SPOT 2

cbuffer LightBlock : register(b1, space3)
{
    float4 lightPositionRange[PH_MAX_LIGHTS];  // xyz=world position, w=range
    float4 lightDirectionKind[PH_MAX_LIGHTS];  // xyz=travel direction, w=kind
    float4 lightColorIntensity[PH_MAX_LIGHTS]; // rgb=color, a=intensity
    float4 lightSpot[PH_MAX_LIGHTS];           // x=cos(outer), y=cos(inner)
    float4 ambientColor;                       // rgb=ambient
    int4 lightCount;                           // x=active lights
    // x=lighting intensity, y=rotation (radians), z=reflection mip count,
    // w=1 when an environment is bound
    float4 environmentParams;
    float4 environmentTint;                    // rgb=tint * intensity
};

// Whether the scene has an environment lighting it, as opposed to the flat
// ambient colour that stands in for one.
bool phHasEnvironment() { return environmentParams.w > 0.5; }

struct PhLightSample
{
    float3 L;         // surface -> light, normalized
    float3 radiance;  // colour * intensity * attenuation
};

// Resolve light `i` at `worldPos`. Returns false when it cannot reach the
// point at all (outside its range, or behind a spot cone), so the caller can
// skip the BRDF entirely.
bool phSampleLight(int i, float3 worldPos, out PhLightSample result)
{
    result.L = float3(0.0, 1.0, 0.0);
    result.radiance = (float3)0.0;

    int kind = (int)lightDirectionKind[i].w;
    float attenuation = 1.0;

    if (kind == PH_LIGHT_DIRECTIONAL)
    {
        result.L = normalize(-lightDirectionKind[i].xyz);
    }
    else
    {
        float3 toLight = lightPositionRange[i].xyz - worldPos;
        float distSq = dot(toLight, toLight);
        if (distSq < 1e-8)
            return false;
        float dist = sqrt(distSq);
        result.L = toLight / dist;

        // Inverse square, windowed smoothly to zero at `range` so a light has
        // bounded influence. The +1 keeps the near field finite instead of
        // blowing up as the distance approaches zero.
        float range = max(lightPositionRange[i].w, 1e-4);
        float ratio = distSq / (range * range);
        float window = saturate(1.0 - ratio * ratio);
        attenuation = (window * window) / (distSq + 1.0);
        if (attenuation <= 0.0)
            return false;

        if (kind == PH_LIGHT_SPOT)
        {
            float cosAngle = dot(normalize(lightDirectionKind[i].xyz), -result.L);
            float cosOuter = lightSpot[i].x;
            float cosInner = lightSpot[i].y;
            float cone = saturate((cosAngle - cosOuter) /
                                  max(cosInner - cosOuter, 1e-4));
            if (cone <= 0.0)
                return false;
            // Squared so the cone edge falls off smoothly rather than linearly.
            attenuation *= cone * cone;
        }
    }

    result.radiance = lightColorIntensity[i].rgb * lightColorIntensity[i].a *
                      attenuation;
    return true;
}

#endif // PH_LIGHTING_HLSLI
