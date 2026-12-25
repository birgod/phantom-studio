#ifndef PH_LIGHTING_HLSLI
#define PH_LIGHTING_HLSLI

// Scene lighting, shared by every built-in surface shader.
// Must match PhLightUniformBlock in PhLighting3d.hpp (std140, 2528 bytes).

#include "area_light.hlsli"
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
// Flat surfaces that shine (area_light.hlsli).
#define PH_LIGHT_RECTANGLE 5
#define PH_LIGHT_DISK 6

// A fragment shader's places, unless the including stage names its own.
#ifndef PH_LIGHT_REG
#define PH_LIGHT_REG b1
#define PH_LIGHT_SPACE space3
#define PH_LIGHT_MAP_SPACE space2
#endif

cbuffer LightBlock : register(PH_LIGHT_REG, PH_LIGHT_SPACE)
{
    float4 lightPositionRange[PH_MAX_LIGHTS];  // xyz=world position, w=range
    float4 lightDirectionKind[PH_MAX_LIGHTS];  // xyz=travel direction, w=kind
    float4 lightColorIntensity[PH_MAX_LIGHTS]; // rgb=color, a=intensity,
                                               // of a surface each point's
    // x=cos(outer), y=cos(inner), z=lens layout for a panoramic projector; of a
    // surface x=1 when it shines both ways, y=how far its middle is from its rim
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
    // Of a surface, the first two columns: from its middle to two of its sides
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
Texture2D shadowAtlasMap : register(PH_SHADOW_TEX_REG, PH_LIGHT_MAP_SPACE);
SamplerState shadowAtlasSmp : register(PH_SHADOW_SMP_REG, PH_LIGHT_MAP_SPACE);
// Every image the frame's sources project, tiled the same way.
Texture2D cookieAtlasMap : register(PH_COOKIE_TEX_REG, PH_LIGHT_MAP_SPACE);
SamplerState cookieAtlasSmp : register(PH_COOKIE_SMP_REG, PH_LIGHT_MAP_SPACE);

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

bool phIsAreaLight(int i) { return (int)lightDirectionKind[i].w >= PH_LIGHT_RECTANGLE; }

// Its surface, from `worldPos`.
PhAreaShape phAreaOf(int i, float3 worldPos)
{
    PhAreaShape shape;
    shape.middle = lightPositionRange[i].xyz - worldPos;
    shape.across = lightFrustum[i]._m00_m10_m20;
    shape.up = lightFrustum[i]._m01_m11_m21;
    shape.facing = lightDirectionKind[i].xyz;
    shape.round = (int)lightDirectionKind[i].w == PH_LIGHT_DISK;
    shape.bothWays = lightSpot[i].x > 0.5;
    return shape;
}

// Whether its map is six, of every way from it: a point light's, a panoramic
// projector's, whose lens covers everything, and a surface's, from its middle.
bool phLooksAllRound(int i)
{
    const int kind = (int)lightDirectionKind[i].w;
    return kind == PH_LIGHT_POINT || kind == PH_LIGHT_PANORAMIC || phIsAreaLight(i);
}

// How far such a map sees. A surface's light ends at the range from its rim.
float phAllRoundReach(int i)
{
    return lightPositionRange[i].w + (phIsAreaLight(i) ? lightSpot[i].y : 0.0);
}

PhDepthMapLookup phPointShadowLookup(int i, float3 worldPos)
{
    return phCubeDepthMapLookup(worldPos - lightPositionRange[i].xyz,
                                phAllRoundReach(i), lightShadowTile[i].xyz,
                                shadowParams.y);
}

// Two numbers from 0 to 1 that are others at every pixel (PCG).
float2 phAnyTwo(float3 worldPos)
{
    uint3 v = asuint(worldPos) * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    return float2(v.xy >> 8) / 16777216.0;
}

// The `k`th of `count` places evenly over a surface light, in halves of its
// sides; `turn` sets one such spread apart from another.
float2 phSpreadOverArea(PhAreaShape shape, int k, int count, float2 turn)
{
    const float even = (k + turn.x) / count;
    // An R1 sequence: no two in a row, none left empty.
    const float other = frac(k * 0.61803399 + turn.y);
    if (!shape.round)
        return float2(even, other) * 2.0 - 1.0;
    float2 place;
    sincos(other * 6.28318530718, place.y, place.x);
    return place * sqrt(even);
}

// What stands `way` from the middle of light `i`, in lengths of `way`; 1e6 where
// nothing does.
float phFirstAlong(int i, float3 way, float reach)
{
    // Scaled well into the map's range, which only its direction matters for.
    const float3 a = abs(way);
    const float most = max(a.x, max(a.y, a.z));
    const PhDepthMapLookup lookup = phCubeDepthMapLookup(
        way * (reach * 0.5 / most), reach, lightShadowTile[i].xyz, shadowParams.y);
    const float extent = lightShadowTile[i].z;
    const float2 uv = phDepthMapClamp(
        lookup.uv, float3(lookup.uv - lookup.local * extent, extent), shadowParams.x);
    const float depth = shadowAtlasMap.SampleLevel(shadowAtlasSmp, uv, 0).r;
    if (depth >= 1.0)
        return 1e6;
    // phCubeDepthMapLookup's depth the other way round.
    const float near = reach * PH_CUBE_DEPTH_NEAR_RATIO;
    return near / (1.0 - depth * (reach - near) / reach) / most;
}

// How much of a surface light is not hidden from `worldPos`, from the one map
// its middle has. What is found there at a share f of the way to the lit point
// hides the place o of the light from it when the map has it at o * (1 - f) / f
// from the lit point. So: what is there that may hide some of it, how far away
// it is on the whole, and how much of the light it then hides (Fernando,
// "Percentage-Closer Soft Shadows", 2005).
float phAreaShadow(int i, float3 worldPos, float3 facet)
{
    const float reach = max(phAllRoundReach(i), 0.01);
    const PhAreaShape shape = phAreaOf(i, worldPos);
    const float3 way = -shape.middle;
    const float3 a = abs(way);
    const float ahead = max(a.x, max(a.y, a.z));
    if (ahead >= reach)
        return 1.0;

    // The map knows nothing smaller than a pixel of it, here in metres.
    const float pixel = 2.0 * ahead * shadowParams.x / lightShadowTile[i].z;
    const float least = 1.5 * pixel / max(length(shape.across), length(shape.up));
    // Along the lit surface, and not a step before it, is what is not hidden.
    const float along = dot(way, facet);
    const float slope = sqrt(max(dot(way, way) - along * along, 0.0)) / max(abs(along), 1e-5);
    const float bias = 0.002 + pixel / ahead * min(slope, 12.0);

    const float2 turn = phAnyTwo(worldPos);
    const int kLooks = 24;
    float found = 0.0;
    float sum = 0.0;
    int k;
    for (k = 0; k < kLooks; ++k)
    {
        // Round the light's rim, which is where a shadow begins, and wider and
        // wider: what is near the light hides it far from the way to its middle.
        float2 place;
        sincos((k * 0.61803399 + turn.y) * 6.28318530718, place.y, place.x);
        if (!shape.round)
            place /= max(abs(place.x), abs(place.y));
        place *= max(least, 4.0 * pow((k + turn.x) / kLooks, 3.0));
        const float3 to = way + shape.across * place.x + shape.up * place.y;
        const float surface = 1.0 / max(dot(to, facet) / along, 0.05);
        const float share = phFirstAlong(i, to, reach);
        if (share >= surface * (1.0 - bias))
            continue;
        const float2 from = place / max((1.0 - share) / share, least);
        if (shape.round ? dot(from, from) > 1.1 : any(abs(from) > 1.05))
            continue;
        sum += share;
        found += 1.0;
    }
    if (found < 0.5)
        return 1.0;

    const float share = min(sum / found, 0.999);
    const float stretch = clamp((1.0 - share) / share, least, 20.0);
    const int kTaps = 32;
    float open = 0.0;
    for (k = 0; k < kTaps; ++k)
    {
        const float2 place = phSpreadOverArea(shape, k, kTaps, turn) * stretch;
        const float3 to = way + shape.across * place.x + shape.up * place.y;
        const float surface = 1.0 / max(dot(to, facet) / along, 0.05);
        open += phFirstAlong(i, to, reach) >= surface * (1.0 - bias) ? 1.0 : 0.0;
    }
    return open / kTaps;
}

// The way the triangle being drawn faces, or away from it. Not to be asked for
// within a loop or a branch, where neighbouring pixels may not go along.
float3 phFacet(float3 worldPos)
{
    const float3 normal = cross(ddx(worldPos), ddy(worldPos));
    const float size = length(normal);
    return size > 0.0 ? normal / size : float3(0.0, 1.0, 0.0);
}

// How much of light `i` reaches `worldPos`: 1 fully lit, 0 fully shadowed.
// A light with no shadow map returns 1, so the caller multiplies
// unconditionally. `facet` is phFacet's.
float phShadowFactor(int i, float3 worldPos, float NdotL, float3 facet)
{
    if (lightShadowTile[i].w < 0.5)
        return 1.0;
    if (phIsAreaLight(i))
        return phAreaShadow(i, worldPos, facet);

    if (phLooksAllRound(i))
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
    float3 L;         // surface -> light, normalized; the middle of one with a size
    float3 radiance;  // colour * intensity * attenuation
    // Of a surface light only: what each of its points sends, and phAreaSide.
    float3 shine;
    float side;
};

// phSampleLight's for a surface light.
bool phSampleArea(int i, float3 worldPos, inout PhLightSample result)
{
    const PhAreaShape shape = phAreaOf(i, worldPos);
    result.side = phAreaSide(shape);
    if (result.side == 0.0)
        return false;
    // Windowed by how far its nearest point is. The square of the distance is in
    // how large it looks.
    const float3 off = shape.middle + phAreaNearest(shape, -shape.middle);
    const float range = max(lightPositionRange[i].w, 1e-4);
    const float ratio = dot(off, off) / (range * range);
    const float window = saturate(1.0 - ratio * ratio);
    if (window <= 0.0)
        return false;
    const float3 flux = phAreaFlux(shape, result.side);
    const float much = length(flux);
    if (much < 1e-7)
        return false;
    result.L = flux / much;
    result.shine = lightColorIntensity[i].rgb *
                   (lightColorIntensity[i].a * window * window);
    result.radiance = result.shine * much;
    return true;
}

// Resolve light `i` at `worldPos`. Returns false when it cannot reach the
// point at all (outside its range, or behind a spot cone), so the caller can
// skip the BRDF entirely.
bool phSampleLight(int i, float3 worldPos, out PhLightSample result)
{
    result.L = float3(0.0, 1.0, 0.0);
    result.radiance = (float3)0.0;
    result.shine = (float3)0.0;
    result.side = 0.0;

    int kind = (int)lightDirectionKind[i].w;
    if (phIsAreaLight(i))
        return phSampleArea(i, worldPos, result);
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

// How much of a sampled light's radiance falls on a surface facing along `N`: the
// cosine, or of a surface light, some of which may be below the horizon, what
// comes to the same.
float phFalling(int i, float3 worldPos, float3 N, PhLightSample light)
{
    if (!phIsAreaLight(i))
        return max(dot(N, light.L), 0.0);
    const float much = max(max(light.radiance.r, light.radiance.g), light.radiance.b);
    const float each = max(max(light.shine.r, light.shine.g), light.shine.b);
    if (much <= 0.0)
        return 0.0;
    return phAreaOnto(phAreaOf(i, worldPos), light.side, N) * each / much;
}

// Where the light is that a mirror facing along `N` shows the eye, or nearest to
// it: for a highlight that is of the light's shape.
float3 phHighlightWay(int i, float3 worldPos, float3 N, float3 V, PhLightSample light)
{
    if (!phIsAreaLight(i))
        return light.L;
    const PhAreaShape shape = phAreaOf(i, worldPos);
    const float3 mirrored = reflect(-V, N);
    const float towards = dot(mirrored, shape.facing);
    float far = dot(shape.middle, shape.facing) / (abs(towards) > 1e-4 ? towards : 1e-4);
    // Not the way of its plane: as far off along it as can be.
    if (far <= 0.0)
        far = 100.0 * length(shape.middle);
    return normalize(shape.middle + phAreaNearest(shape, mirrored * far - shape.middle));
}

#endif // PH_LIGHTING_HLSLI
