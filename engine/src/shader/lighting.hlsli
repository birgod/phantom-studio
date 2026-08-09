#ifndef PH_LIGHTING_HLSLI
#define PH_LIGHTING_HLSLI

// Scene lighting, shared by every built-in surface shader.
// Must match PhLightUniformBlock in PhLighting3d.hpp (std140, 1872 bytes).

#include "depthmap.hlsli"

#define PH_MAX_LIGHTS 8

#define PH_LIGHT_DIRECTIONAL 0
#define PH_LIGHT_POINT 1
#define PH_LIGHT_SPOT 2
// A projector: a rectangular frustum instead of a cone, and the only kind that
// carries an image. What it covers is a matrix, not a pair of angles.
#define PH_LIGHT_PROJECTOR 3
// A projector whose lens covers every direction rather than a frustum. Its
// image is read by direction through the layout it was written in.
#define PH_LIGHT_PANORAMIC 4

cbuffer LightBlock : register(b1, space3)
{
    float4 lightPositionRange[PH_MAX_LIGHTS];  // xyz=world position, w=range
    float4 lightDirectionKind[PH_MAX_LIGHTS];  // xyz=travel direction, w=kind
    float4 lightColorIntensity[PH_MAX_LIGHTS]; // rgb=color, a=intensity
    // x=cos(outer), y=cos(inner), z=lens layout for a panoramic projector
    float4 lightSpot[PH_MAX_LIGHTS];
    float4 ambientColor;                       // rgb=ambient
    int4 lightCount;                           // x=active lights
    // x=lighting intensity, y=rotation (radians), z=reflection mip count,
    // w=1 when an environment is bound
    float4 environmentParams;
    float4 environmentTint;                    // rgb=tint * intensity
    float4x4 lightShadowViewProjection[PH_MAX_LIGHTS];
    // xy=tile origin in uv, z=tile extent, w=1 when the light casts
    float4 lightShadowTile[PH_MAX_LIGHTS];
    float4 shadowParams;                       // x=one atlas texel in uv
    float4x4 lightFrustum[PH_MAX_LIGHTS];
    // xy=cookie tile origin in uv, z=extent, w=1 when an image is bound
    float4 lightCookieTile[PH_MAX_LIGHTS];
};

// Every shadow map this frame, packed into tiles of one texture. Which slot it
// lands on depends on how many maps the including variant declares before it,
// so the caller names the registers -- the atlas is always last.
#if !defined(PH_SHADOW_TEX_REG) || !defined(PH_SHADOW_SMP_REG) || \
    !defined(PH_COOKIE_TEX_REG) || !defined(PH_COOKIE_SMP_REG)
#error "define PH_SHADOW_/PH_COOKIE_ TEX_REG and SMP_REG before including lighting.hlsli"
#endif
Texture2D shadowAtlasMap : register(PH_SHADOW_TEX_REG, space2);
SamplerState shadowAtlasSmp : register(PH_SHADOW_SMP_REG, space2);
// Every image the frame's sources project, tiled the same way.
Texture2D cookieAtlasMap : register(PH_COOKIE_TEX_REG, space2);
SamplerState cookieAtlasSmp : register(PH_COOKIE_SMP_REG, space2);

// Whether the scene has an environment lighting it, as opposed to the flat
// ambient colour that stands in for one.
bool phHasEnvironment() { return environmentParams.w > 0.5; }

// How much of light `i` reaches `worldPos`: 1 fully lit, 0 fully shadowed.
// A light with no shadow map returns 1, so the caller multiplies
// unconditionally.
// A point light's map is six, laid out in six consecutive tiles. Which face a
// surface falls on, and where in it, comes from the same three vectors the map
// was rendered with -- see phPointShadowFaceBasis in PhLighting3d.cpp.
//
// The depth to compare is closed form, so no matrix is carried per face:
// ndc.z = f/(f-n) * (1 - n/w), where w is the distance along the face's axis.
// That is the perspective matrix in PhProjection3d, written out.
PhDepthMapLookup phPointShadowLookup(int i, float3 worldPos)
{
    float3 d = worldPos - lightPositionRange[i].xyz;
    float3 a = abs(d);

    float3 tangent, bitangent, normal;
    uint face;
    if (a.x >= a.y && a.x >= a.z)
    {
        face = d.x >= 0.0 ? 0 : 1;
        normal = float3(d.x >= 0.0 ? 1.0 : -1.0, 0.0, 0.0);
        tangent = float3(0.0, 0.0, d.x >= 0.0 ? -1.0 : 1.0);
        bitangent = float3(0.0, 1.0, 0.0);
    }
    else if (a.y >= a.z)
    {
        face = d.y >= 0.0 ? 2 : 3;
        normal = float3(0.0, d.y >= 0.0 ? 1.0 : -1.0, 0.0);
        tangent = float3(1.0, 0.0, 0.0);
        bitangent = float3(0.0, 0.0, d.y >= 0.0 ? 1.0 : -1.0);
    }
    else
    {
        face = d.z >= 0.0 ? 4 : 5;
        normal = float3(0.0, 0.0, d.z >= 0.0 ? 1.0 : -1.0);
        tangent = float3(d.z >= 0.0 ? 1.0 : -1.0, 0.0, 0.0);
        bitangent = float3(0.0, 1.0, 0.0);
    }

    PhDepthMapLookup result;
    result.uv = float2(0.0, 0.0);
    result.local = float2(0.0, 0.0);
    result.depth = 0.0;
    result.inside = false;

    float w = dot(d, normal);
    if (w <= 1e-6)
        return result;

    float farPlane = max(lightPositionRange[i].w, 0.01);
    float nearPlane = farPlane * 0.005;
    if (w >= farPlane)
        return result;

    result.local = float2(0.5 + 0.5 * dot(d, tangent) / w,
                          0.5 - 0.5 * dot(d, bitangent) / w);
    result.depth = (farPlane / (farPlane - nearPlane)) *
                   (1.0 - nearPlane / w);

    // Face k sits k tiles on from the first, which is what the light's own
    // rectangle names. Stepping in tile indices rather than carrying six
    // rectangles is why the atlas's width has to reach the shader.
    float extent = lightShadowTile[i].z;
    float side = max(shadowParams.y, 1.0);
    float firstIndex = round(lightShadowTile[i].y / extent) * side +
                       round(lightShadowTile[i].x / extent);
    float index = firstIndex + (float)face;
    float2 origin = float2(fmod(index, side), floor(index / side)) * extent;

    result.uv = origin + result.local * extent;
    result.inside = true;
    return result;
}

float phShadowFactor(int i, float3 worldPos, float NdotL)
{
    if (lightShadowTile[i].w < 0.5)
        return 1.0;

    // A lens that covers everything sees the way a point light does.
    int shadowKind = (int)lightDirectionKind[i].w;
    if (shadowKind == PH_LIGHT_POINT || shadowKind == PH_LIGHT_PANORAMIC)
    {
        PhDepthMapLookup faceLookup = phPointShadowLookup(i, worldPos);
        if (!faceLookup.inside)
            return 1.0;
        float bias = lerp(0.004, 0.0004, saturate(NdotL));
        float mapped =
            shadowAtlasMap.SampleLevel(shadowAtlasSmp, faceLookup.uv, 0).r;
        return (faceLookup.depth - bias) <= mapped ? 1.0 : 0.0;
    }

    PhDepthMapLookup lookup = phDepthMapProject(
        lightShadowViewProjection[i], worldPos, lightShadowTile[i].xyz);
    // Outside what the light's map covers, so nothing is known to occlude it.
    if (!lookup.inside)
        return 1.0;

    // Slope-scaled: a surface the light grazes spans far more depth across one
    // texel than one it faces, so it needs more room before it shadows itself.
    // A constant bias big enough for the grazing case detaches every contact
    // shadow in the scene.
    float bias = lerp(0.004, 0.0004, saturate(NdotL));

    // 3x3 PCF, every tap kept inside this light's own tile.
    float texel = shadowParams.x;
    float lit = 0.0;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            float2 tap = phDepthMapClamp(lookup.uv + float2(x, y) * texel,
                                         lightShadowTile[i].xyz, texel);
            float mapped = shadowAtlasMap.SampleLevel(shadowAtlasSmp, tap, 0).r;
            lit += (lookup.depth - bias) <= mapped ? 1.0 : 0.0;
        }
    }
    return lit / 9.0;
}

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

        if (kind == PH_LIGHT_PANORAMIC)
        {
            // No frustum to fall inside or outside of: every direction from
            // here is somewhere in the image, or nowhere at all. The matrix
            // turns the world direction into the projector's own frame, since
            // a layout is written about an up axis.
            float3 local = normalize(mul((float3x3)lightFrustum[i], -toLight));
            int layout = (int)lightSpot[i].z;
            if (!phEnvDirectionCovered(local, layout))
                return false;
            if (lightCookieTile[i].w > 0.5)
            {
                float2 imageUv = phEnvDirectionToUv(local, layout);
                float2 uv = lightCookieTile[i].xy +
                            saturate(imageUv) * lightCookieTile[i].z;
                float4 image = cookieAtlasMap.SampleLevel(cookieAtlasSmp, uv, 0);
                result.radiance = pow(max(image.rgb, 0.0), 2.2) * image.a;
                result.radiance *= lightColorIntensity[i].rgb *
                                   lightColorIntensity[i].a * attenuation;
                result.L = normalize(toLight);
                return true;
            }
        }
        else if (kind == PH_LIGHT_PROJECTOR)
        {
            // A rectangle, not a cone: the frustum's own matrix says what is
            // covered, and where in the image each covered point falls.
            PhDepthMapLookup lookup = phDepthMapProject(
                lightFrustum[i], worldPos, lightCookieTile[i].xyz);
            if (!lookup.inside)
                return false;
            if (lightCookieTile[i].w > 0.5)
            {
                float4 image = cookieAtlasMap.SampleLevel(cookieAtlasSmp,
                                                          lookup.uv, 0);
                // The image is authored for display; the scene is lit in
                // linear, the same conversion an unlit surface makes.
                result.radiance = pow(max(image.rgb, 0.0), 2.2) * image.a;
                result.radiance *= lightColorIntensity[i].rgb *
                                   lightColorIntensity[i].a * attenuation;
                result.L = normalize(toLight);
                return true;
            }
        }
        else if (kind == PH_LIGHT_SPOT)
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
