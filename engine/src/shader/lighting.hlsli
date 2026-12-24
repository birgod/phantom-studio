#ifndef PH_LIGHTING_HLSLI
#define PH_LIGHTING_HLSLI

// Scene lighting, shared by every built-in surface shader.
// Must match PhLightUniformBlock in PhLighting3d.hpp (std140, 2528 bytes).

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
    // xy=cookie tile origin in uv, z=extent, w=1 when an image is bound (2 when
    // it is linear light already, phCookieRadiance)
    float4 lightCookieTile[PH_MAX_LIGHTS];
    // A projector's lens (phBendToPicture): zero width when it bends nothing
    float4 lightBendFrame[PH_MAX_LIGHTS];
    float4 lightBendPixel[PH_MAX_LIGHTS];
    float4 lightBendRadial[PH_MAX_LIGHTS];
    float4 lightBendRational[PH_MAX_LIGHTS];
    // The world to x, y and w of the view, and to metres along it, by rows
    float4 occlusionView[4];
    // xy=the picture's size (0: no occlusion), z=metres, w=share of the lamps'
    float4 occlusionParams;
    // The room the environment is, when it is one: the world to -1..1 each way
    // by rows, then xyz=where it was taken from, w=1 for a room
    float4 environmentRoom[4];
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

#ifdef PH_OCCLUSION_TEX_REG
// How much of the light from all round there is at every other pixel of the
// view, and how many metres along it that is (ambient_occlusion.frag.hlsl).
//
// Read through its sampler, in the middle of a pixel, and not with Load: of the
// textures of a shader some of which have a sampler, shadercross numbers one
// that has none wrongly for Metal, and the shader does not compile there.
Texture2D occlusionMap : register(PH_OCCLUSION_TEX_REG, space2);
SamplerState occlusionSmp : register(PH_OCCLUSION_SMP_REG, space2);

// That at a point of the view: 1 all of it. By the world, not by the pixel,
// which an edge drawn by several samples does not say. What is nowhere near as
// far as what was measured there -- something seen through, or left out of the
// measuring -- gets all.
float phAmbientOcclusion(float3 worldPos)
{
    if (occlusionParams.x < 0.5)
        return 1.0;
    const float4 at = float4(worldPos, 1.0);
    const float metres = dot(occlusionView[3], at);
    // A floor seen at a low angle is far from one pixel to the next.
    const float slope = fwidth(metres);
    const float w = dot(occlusionView[2], at);
    if (w <= 0.0)
        return 1.0;
    const float2 screen =
        float2(dot(occlusionView[0], at), dot(occlusionView[1], at)) / w;
    const float2 pixel =
        float2(screen.x + 1.0, 1.0 - screen.y) * 0.5 * occlusionParams.xy;
    const float2 spot = (pixel - 0.5) * 0.5;
    const int2 corner = int2(floor(spot));
    const float2 between = spot - float2(corner);
    const int2 last = (int2(occlusionParams.xy) + 1) / 2 - 1;
    float2 whole; // of the texture, which may be larger than the view
    occlusionMap.GetDimensions(whole.x, whole.y);
    const float tolerance = max(occlusionParams.z * 0.25, metres * 0.02) + slope * 3.0;
    float sum = 0.0;
    float total = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        const int2 step = int2(i & 1, i >> 1);
        const float2 there =
            occlusionMap.SampleLevel(occlusionSmp,
                                     (float2(clamp(corner + step, 0, last)) + 0.5) / whole, 0.0).rg;
        const float2 share = lerp(1.0 - between, between, float2(step));
        const float weight =
            there.y <= 0.0 ? 0.0
                           : share.x * share.y *
                                 saturate(2.0 - 2.0 * abs(there.y - metres) /
                                                    tolerance);
        sum += there.x * weight;
        total += weight;
    }
    return total > 1e-3 ? sum / total : 1.0;
}

// How much of a lamp's light there is where there is `open` of that from all
// round.
float phLampOcclusion(float open) { return lerp(1.0, open, occlusionParams.w); }
#endif

// Whether the scene has an environment lighting it, as opposed to the flat
// ambient colour that stands in for one.
bool phHasEnvironment() { return environmentParams.w > 0.5; }

// Which way the environment has what is seen from `worldPos` along `way`. A sky
// is as far off as can be, and has it that same way; of a room it is the point
// of the wall the ray meets, seen from where the room was taken from.
float3 phEnvironmentWay(float3 worldPos, float3 way)
{
    if (environmentRoom[3].w < 0.5)
        return way;
    float3 from;
    float3 along;
    for (int axis = 0; axis < 3; ++axis)
    {
        from[axis] = dot(environmentRoom[axis], float4(worldPos, 1.0));
        along[axis] = dot(environmentRoom[axis].xyz, way);
    }
    // Outside there is no wall it would meet from within.
    if (any(abs(from) > 1.0))
        return way;
    const float3 walls =
        (1.0 - from * sign(along)) / max(abs(along), (float3)1e-6);
    const float reach = min(walls.x, min(walls.y, walls.z));
    return normalize(worldPos + way * reach - environmentRoom[3].xyz);
}

// What light `i`'s image sends out, from a sample of its tile. A picture
// authored for display is decoded, the same conversion an unlit surface
// makes, since the scene is lit in linear; an image of linear light already
// (an HDR video) is as it is.
float3 phCookieRadiance(int i, float4 image)
{
    float3 light = lightCookieTile[i].w > 1.5 ? max(image.rgb, 0.0)
                                               : pow(max(image.rgb, 0.0), 2.2);
    return light * image.a;
}

// How much of light `i` reaches `worldPos`: 1 fully lit, 0 fully shadowed.
// A light with no shadow map returns 1, so the caller multiplies
// unconditionally.
// A point light's map is six, and so is a panoramic projector's. Both ask the
// same question of the same atlas, and phCubeDepthMapLookup answers it.
PhDepthMapLookup phPointShadowLookup(int i, float3 worldPos)
{
    return phCubeDepthMapLookup(worldPos - lightPositionRange[i].xyz,
                                lightPositionRange[i].w,
                                lightShadowTile[i].xyz, shadowParams.y);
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
                result.radiance = phCookieRadiance(i, image);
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
            // Through the lens: which pixel of the picture lands here, if
            // any does -- with or without an image, the lens decides what
            // is lit.
            float2 picture;
            if (!phBendToPicture(lookup.local, lightBendFrame[i],
                                 lightBendPixel[i], lightBendRadial[i],
                                 lightBendRational[i], picture))
                return false;
            if (lightCookieTile[i].w > 0.5)
            {
                float2 cookieUv = lightCookieTile[i].xy +
                                  picture * lightCookieTile[i].z;
                float4 image = cookieAtlasMap.SampleLevel(cookieAtlasSmp,
                                                          cookieUv, 0);
                result.radiance = phCookieRadiance(i, image);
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
