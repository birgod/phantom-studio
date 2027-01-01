#ifndef PH_LIGHTING_HLSLI
#define PH_LIGHTING_HLSLI

// Scene lighting, shared by every built-in surface shader.
// Must match PhLightUniformBlock in PhLighting3d.hpp (std140, 336 bytes) and
// PhPackedLight in PhLightBuffer.hpp.

#include "area_light.hlsli"
#include "depthmap.hlsli"

#define PH_LIGHT_BYTES 336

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
// No light: what it reaches is made another surface (decal.hlsli).
#define PH_LIGHT_DECAL 7

// A fragment shader's places, unless the including stage names its own.
#ifndef PH_LIGHT_REG
#define PH_LIGHT_REG b1
#define PH_LIGHT_SPACE space3
#define PH_LIGHT_MAP_SPACE space2
#endif

cbuffer LightBlock : register(PH_LIGHT_REG, PH_LIGHT_SPACE)
{
    float4 ambientColor;                       // rgb=ambient, w=1 when occlusion goes
                                               // by what the surface is like
    // x=lights there are, y=words of a mask that say something of them, z=where
    // in sceneLights the grid's masks begin, w=1 with a grid
    int4 lightCount;
    // x=lighting intensity, y=rotation (radians), z=reflection mip count,
    // w=1 when an environment is bound
    float4 environmentParams;
    float4 environmentTint;                    // rgb=tint * intensity, w=how much
                                               // rougher what bends within a pixel is
    float4 shadowParams;                       // x=one atlas texel in uv, y=how dark
                                               // shadows are, z=1 + the light
                                               // that occlusionMap has the
                                               // contact shadows of
    // The world to x, y and w of the view, and to metres along it, by rows
    float4 occlusionView[4];
    // xy=the picture's size, z=metres, w=share of the lamps'
    float4 occlusionParams;
    // Of occlusionMap. x: 1 what a surface is to a mirrored ray is drawn, in
    // place of its colour, 2 what it mirrors is there, 3 what light things throw
    // on it, 4 both, one under the other; y=whether the occlusion is, z=how many
    // rows further down, w=1 the light that surfaces it scatters in get is
    // drawn, in place of their colour
    float4 mirrorParams;
    // The room the environment is, when it is one: the world to -1..1 each way
    // by rows, then xyz=where it was taken from, w=1 for a room
    float4 environmentRoom[4];
    uint4 lightReaching[2]; // those that light what is drawn, a bit each
    float4 lightGridRows[3]; // the world to x, y and w of the view
    float4 lightGridDepths;  // log2(w) * x + y is which of its depths it is in,
                             // z=1 when there are decals among them
};

// Every shadow map this frame, packed into tiles of one texture. Which slot it
// lands on depends on how many maps the including variant declares before it,
// so the caller names the registers -- the atlas is always last.
#if !defined(PH_SHADOW_TEX_REG) || !defined(PH_SHADOW_SMP_REG) || \
    !defined(PH_COOKIE_TEX_REG) || !defined(PH_COOKIE_SMP_REG) || !defined(PH_LIGHTS_REG)
#error "define PH_SHADOW_/PH_COOKIE_ TEX_REG and SMP_REG, and PH_LIGHTS_REG, before including lighting.hlsli"
#endif
Texture2D shadowAtlasMap : register(PH_SHADOW_TEX_REG, PH_LIGHT_MAP_SPACE);
SamplerState shadowAtlasSmp : register(PH_SHADOW_SMP_REG, PH_LIGHT_MAP_SPACE);
// Every image the frame's sources project, tiled the same way.
Texture2D cookieAtlasMap : register(PH_COOKIE_TEX_REG, PH_LIGHT_MAP_SPACE);
SamplerState cookieAtlasSmp : register(PH_COOKIE_SMP_REG, PH_LIGHT_MAP_SPACE);
// The view's lights, PH_LIGHT_BYTES each, then the masks of its grid
// (PhLightGrid). A storage buffer comes after every texture there is.
ByteAddressBuffer sceneLights : register(PH_LIGHTS_REG, PH_LIGHT_MAP_SPACE);

float4 phOfLight(int i, uint at) { return asfloat(sceneLights.Load4(i * PH_LIGHT_BYTES + at)); }

float4x4 phMatrixOfLight(int i, uint at)
{
    // By columns.
    return transpose(float4x4(phOfLight(i, at), phOfLight(i, at + 16),
                              phOfLight(i, at + 32), phOfLight(i, at + 48)));
}

// xyz=world position, w=range
float4 lightPositionRange(int i) { return phOfLight(i, 0); }
// xyz=travel direction, w=kind
float4 lightDirectionKind(int i) { return phOfLight(i, 16); }
// rgb=color, a=intensity, of a surface each point's
float4 lightColorIntensity(int i) { return phOfLight(i, 32); }
// x=cos(outer), y=cos(inner), z=lens layout for a panoramic projector, and of a
// bulb 1 when it falls off by the square of the distance to the letter; of a
// surface x=1 when it shines both ways, y=how far its middle is from its rim; of
// a directional light x=how many maps it has for this view, 0 with one for all.
// w=how large it is: a bulb's radius, the tangent of half the angle that light
// that goes one way comes from
float4 lightSpot(int i) { return phOfLight(i, 48); }
float4x4 lightShadowViewProjection(int i) { return phMatrixOfLight(i, 64); }
// xy=tile origin in uv, z=tile extent, w=1 when the light casts
float4 lightShadowTile(int i) { return phOfLight(i, 128); }
float4x4 lightFrustum(int i) { return phMatrixOfLight(i, 144); }
// Of a directional light: where in its map of all map `k` is of. x and y there,
// in -1..1, times z, and xy on top
float3 lightCascade(int i, int k) { return phOfLight(i, 144 + 16 * k).xyz; }
// Of a surface: from its middle to the middle of two of its sides
float3 lightHalfAcross(int i) { return phOfLight(i, 144).xyz; }
float3 lightHalfUp(int i) { return phOfLight(i, 160).xyz; }
// xy=cookie tile origin in uv, z=extent, w=1 when an image is bound (2 when it
// is linear light already, phCookieRadiance)
float4 lightCookieTile(int i) { return phOfLight(i, 208); }
// A projector's lens (phBendToPicture): zero width when it bends nothing
float4 lightBendFrame(int i) { return phOfLight(i, 224); }
float4 lightBendPixel(int i) { return phOfLight(i, 240); }
float4 lightBendRadial(int i) { return phOfLight(i, 256); }
float4 lightBendRational(int i) { return phOfLight(i, 272); }
// The smoke in its way: xy=where its views begin in the cookie atlas in uv,
// z=the extent of one, w=how many are side by side, 0 without smoke
float4 lightSmokeTile(int i) { return phOfLight(i, 288); }
// x=metres to where the smoke begins, y=1 by how many it goes on for, z=half a
// pixel of a view, as a part of it
float4 lightSmokeReach(int i) { return phOfLight(i, 304); }
// The particles in its way, as its smoke
float4 lightParticleTile(int i) { return phOfLight(i, 320); }

// Goes through the lights, in their order:
//
//   PhLightWalk walk = phLightsAt(worldPos);
//   int i;
//   while (phNextLight(walk, i))
struct PhLightWalk
{
    int word;
    uint left;  // of that word's lights, those still to come
    uint3 grid; // where the masks of the place are, in bytes
    bool isInGrid;
};

// All that light what is drawn, wherever it is.
PhLightWalk phAllLights()
{
    PhLightWalk walk;
    walk.word = -1;
    walk.left = 0;
    // Not to look at, but so that the buffer is read before any loop, whatever
    // the lights: Mesa's software renderer crashes where it is only read in
    // one that no pixel goes through (25.2). isInGrid is false; said like this
    // the compiler does not know, and leaves the reading there.
    walk.grid = sceneLights.Load(0);
    walk.isInGrid = lightCount.w < 0;
    return walk;
}

// Those of them that may reach a place in the view. By the world, not by the
// pixel, which an edge drawn by several samples does not say.
PhLightWalk phLightsAt(float3 worldPos)
{
    PhLightWalk walk = phAllLights();
    if (lightCount.w == 0)
        return walk;
    const float4 at = float4(worldPos, 1.0);
    const float3 seen = float3(dot(lightGridRows[0], at), dot(lightGridRows[1], at),
                               dot(lightGridRows[2], at));
    // Out of the picture the grid knows nothing.
    if (seen.z <= 0.0 || any(abs(seen.xy) >= seen.z))
        return walk;
    const float3 part = float3((seen.xy / seen.z * 0.5 + 0.5) * 64.0,
                               log2(seen.z) * lightGridDepths.x + lightGridDepths.y);
    walk.grid = lightCount.z +
                ((uint3)clamp(floor(part), 0.0, 63.0) + uint3(0, 64, 128)) * 32;
    walk.isInGrid = true;
    return walk;
}

bool phNextLight(inout PhLightWalk walk, out int i)
{
    i = 0;
    while (walk.left == 0)
    {
        ++walk.word;
        if (walk.word >= lightCount.y)
            return false;
        walk.left = lightReaching[walk.word >> 2][walk.word & 3];
        if (walk.isInGrid && walk.left != 0)
        {
            const uint3 at = walk.grid + walk.word * 4;
            walk.left &= sceneLights.Load(at.x) & sceneLights.Load(at.y) &
                         sceneLights.Load(at.z);
        }
    }
    i = walk.word * 32 + (int)firstbitlow(walk.left);
    walk.left &= walk.left - 1;
    return true;
}

// How much of light shadowParams.z - 1 nothing close by is in the way of, once
// phAmbientOcclusion has been asked.
static float phContact = 1.0;

#ifdef PH_OCCLUSION_TEX_REG
// How much of the light from all round there is at every other pixel of the
// view, how many metres along it that is, and how much of one light nothing
// close by is in the way of (ambient_occlusion.frag.hlsl).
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
//
// Notes besides how much of one light nothing close by is in the way of, for
// phShadowFactor.
float phAmbientOcclusion(float3 worldPos)
{
    phContact = 1.0;
    if (mirrorParams.y < 0.5)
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
    float2 sum = (float2)0.0;
    float total = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        const int2 step = int2(i & 1, i >> 1);
        const float3 there =
            occlusionMap.SampleLevel(occlusionSmp,
                                     (float2(clamp(corner + step, 0, last)) + float2(0.5, mirrorParams.z + 0.5)) / whole, 0.0).rgb;
        const float2 share = lerp(1.0 - between, between, float2(step));
        const float weight =
            there.y <= 0.0 ? 0.0
                           : share.x * share.y *
                                 saturate(2.0 - 2.0 * abs(there.y - metres) /
                                                    tolerance);
        sum += there.xz * weight;
        total += weight;
    }
    if (total <= 1e-3)
        return 1.0;
    phContact = sum.y / total;
    return sum.x / total;
}

// How much of a lamp's light there is where there is `open` of that from all
// round.
// The pixel of the view that `worldPos` is at, of what is so many rows down.
float4 phOfViewHere(float3 worldPos, float down)
{
    const float4 at = float4(worldPos, 1.0);
    const float w = dot(occlusionView[2], at);
    if (w <= 0.0)
        return 0.0;
    const float2 screen = float2(dot(occlusionView[0], at), dot(occlusionView[1], at)) / w;
    float2 whole;
    occlusionMap.GetDimensions(whole.x, whole.y);
    const float2 pixel = floor(float2(screen.x + 1.0, 1.0 - screen.y) * 0.5 * occlusionParams.xy);
    return occlusionMap.SampleLevel(
        occlusionSmp, (clamp(pixel, 0.0, occlusionParams.xy - 1.0) + float2(0.5, down + 0.5)) / whole, 0.0);
}

// What of the view the surface at `worldPos` mirrors, times how sure that is,
// which is in a (reflections.frag.hlsl).
float4 phMirroredHere(float3 worldPos)
{
    if (mirrorParams.x != 2.0 && mirrorParams.x != 4.0)
        return 0.0;
    return phOfViewHere(worldPos, 0.0);
}

// The light that what the view shows throws on it, times how much of what is
// above it that is, which is in a (bounced_light.frag.hlsl).
float4 phBouncedHere(float3 worldPos)
{
    if (mirrorParams.x < 2.5)
        return 0.0;
    return phOfViewHere(worldPos, mirrorParams.x > 3.5 ? occlusionParams.y : 0.0);
}

float phLampOcclusion(float open) { return lerp(1.0, open, occlusionParams.w); }
#endif

// How much of the light from all round there is where `open` of it gets in, with
// what the walls of a crease of that colour throw on into it: light ones are
// less dark, and deeper in colour (Jimenez et al., "Practical Realtime
// Strategies for Accurate Indirect Occlusion", 2016). `open` itself unless the
// view asks for it.
float3 phOpenTo(float open, float3 color)
{
    if (ambientColor.w < 0.5)
        return (float3)open;
    const float3 c = saturate(color);
    const float3 a = 2.0404 * c - 0.3324;
    const float3 b = -4.7951 * c + 0.6417;
    const float3 d = 2.7552 * c + 0.6903;
    return saturate(max((float3)open, ((open * a + b) * open + d) * open));
}

// How much of what is all round a surface mirrors where `open` of the light from
// there gets in. A smooth one looks one way only: head on out past what closes
// the crease, at a slant into it (Lagarde and de Rousiers, "Moving Frostbite to Physically
// Based Rendering", 2014). `alpha` is the square of its roughness.
//
// That comes to none at all at a slant. But what is mirrored there is what
// closes the crease, and as much light falls on that: so not less than of a
// crease in a crease.
float phOpenToMirror(float open, float NdotV, float alpha)
{
    if (ambientColor.w < 0.5)
        return open;
    const float seen = pow(max(NdotV + open, 1e-4), exp2(-16.0 * alpha - 1.0)) - 1.0 + open;
    return clamp(seen, open * open, 1.0);
}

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
    float3 light = lightCookieTile(i).w > 1.5 ? max(image.rgb, 0.0)
                                               : pow(max(image.rgb, 0.0), 2.2);
    return light * image.a;
}

// As many as PhAreaPicture draws, each half as large as the one before.
#define PH_AREA_PICTURE_LEVELS 10
// How many pixels of the largest the light comes from, on a surface as far off
// as it is wide.
#define PH_AREA_PICTURE_BLUR 500.0

// The picture of a surface light in one of its sizes, which lie in its tile as
// PhAreaPicture says.
float4 phAreaPictureAt(float4 tile, float2 uv, int level)
{
    const float size = exp2(-1.0 - level);
    const float2 corner =
        level == 0 ? (float2)0.0 : float2(0.5, 0.5 - exp2(-(float)level));
    const float edge = 0.5 / 1024.0;
    const float2 at = corner + clamp(uv * size, edge, size - edge);
    return cookieAtlasMap.SampleLevel(cookieAtlasSmp, tile.xy + at * tile.z, 0);
}

// What surface light `i` shows there, as linear light: 1 without a picture.
float3 phAreaPicture(int i, PhAreaPlace place)
{
    const float4 tile = lightCookieTile(i);
    if (tile.w < 0.5)
        return (float3)1.0;
    // Upright from the side it shines to, where `across` goes to the left.
    const float2 uv = 0.5 - 0.5 * place.spot;
    const float level = clamp(log2(max(place.blur, 1e-6) * PH_AREA_PICTURE_BLUR),
                              0.0, PH_AREA_PICTURE_LEVELS - 1.0);
    const int sharper = (int)level;
    const float4 light =
        lerp(phAreaPictureAt(tile, uv, sharper),
             phAreaPictureAt(tile, uv, min(sharper + 1, PH_AREA_PICTURE_LEVELS - 1)),
             level - sharper);
    // A disk's is not in the corners.
    return light.rgb / max(light.a, 1e-3);
}

bool phIsAreaLight(int i)
{
    const int kind = (int)lightDirectionKind(i).w;
    return kind == PH_LIGHT_RECTANGLE || kind == PH_LIGHT_DISK;
}

// Its surface, from `worldPos`.
PhAreaShape phAreaOf(int i, float3 worldPos)
{
    PhAreaShape shape;
    shape.middle = lightPositionRange(i).xyz - worldPos;
    shape.across = lightHalfAcross(i);
    shape.up = lightHalfUp(i);
    shape.facing = lightDirectionKind(i).xyz;
    shape.round = (int)lightDirectionKind(i).w == PH_LIGHT_DISK;
    shape.bothWays = lightSpot(i).x > 0.5;
    return shape;
}

// Whether its map is six, of every way from it: a point light's, a panoramic
// projector's, whose lens covers everything, and a surface's, from its middle.
bool phLooksAllRound(int i)
{
    const int kind = (int)lightDirectionKind(i).w;
    return kind == PH_LIGHT_POINT || kind == PH_LIGHT_PANORAMIC || phIsAreaLight(i);
}

// How far such a map sees. A surface's light ends at the range from its rim.
float phAllRoundReach(int i)
{
    return lightPositionRange(i).w + (phIsAreaLight(i) ? lightSpot(i).y : 0.0);
}

PhDepthMapLookup phPointShadowLookup(int i, float3 worldPos)
{
    return phCubeDepthMapLookup(worldPos - lightPositionRange(i).xyz,
                                phAllRoundReach(i), lightShadowTile(i).xyz);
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

// How a light that shines from a place sees what is `way` from it: how far along
// the middle of its map, or of that of the six that is of it, and how large a
// pixel of it is there.
struct PhMapSight
{
    float ahead;
    float pixel;
};
PhMapSight phSightOf(int i, float3 way)
{
    PhMapSight sight;
    const float pixels = lightShadowTile(i).z / shadowParams.x;
    if (phLooksAllRound(i))
    {
        const float3 a = abs(way);
        sight.ahead = max(a.x, max(a.y, a.z));
        sight.pixel = 2.0 * sight.ahead / pixels;
    }
    else
    {
        const float4x4 view = lightShadowViewProjection(i);
        sight.ahead = dot(view[3].xyz, way);
        sight.pixel = 2.0 * sight.ahead /
                      (length(view[0].xyz - view[3].xyz * dot(view[0].xyz, view[3].xyz)) * pixels);
    }
    return sight;
}

// The pixel of its map that `way` goes through.
struct PhMapPixel
{
    float3 way;  // through the middle of it, 1 along the middle of the map
    float first; // how far along that what stands there is; 1e6 for nothing
};
PhMapPixel phPixelAlong(int i, float3 way)
{
    PhMapPixel result;
    result.way = way;
    result.first = 1e6;
    float3 tile = lightShadowTile(i).xyz;
    const float pixels = round(tile.z / shadowParams.x);
    float2 local;
    // Depth there is a - b / metres.
    float a, b;
    if (phLooksAllRound(i))
    {
        const PhCubeFaceHit hit = phCubeFaceOf(way);
        local = (clamp(floor(hit.local * pixels), 0.0, pixels - 1.0) + 0.5) / pixels;
        result.way = phCubeFaceWay(hit.face, local);
        tile = phCubeMapTile(tile, hit.face);
        // phCubeDepthMapLookup's.
        const float reach = max(phAllRoundReach(i), 0.01);
        const float near = reach * PH_CUBE_DEPTH_NEAR_RATIO;
        a = reach / (reach - near);
        b = a * near;
    }
    else
    {
        const float4x4 view = lightShadowViewProjection(i);
        const float3 ahead = view[3].xyz;
        const float w = dot(ahead, way);
        const float2 at = float2(dot(view[0].xyz, way), dot(view[1].xyz, way)) / max(w, 1e-6);
        if (w <= 0.0 || any(abs(at) >= 1.0))
            return result;
        local = (floor(float2(at.x + 1.0, 1.0 - at.y) * 0.5 * pixels) + 0.5) / pixels;
        // What is ahead is not in the middle where the lens is shifted.
        const float2 middle = float2(dot(view[0].xyz, ahead), dot(view[1].xyz, ahead));
        const float3 right = view[0].xyz - ahead * middle.x;
        const float3 up = view[1].xyz - ahead * middle.y;
        const float2 off = float2(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0) - middle;
        result.way = ahead + right * (off.x / dot(right, right)) + up * (off.y / dot(up, up));
        a = dot(view[2].xyz, ahead);
        b = -dot(view[2], float4(lightPositionRange(i).xyz, 1.0));
    }
    const float depth =
        shadowAtlasMap.SampleLevel(shadowAtlasSmp, tile.xy + local * tile.z, 0).r;
    if (depth < 1.0)
        result.first = b / max(a - depth, 1e-9);
    return result;
}

// What stands `way` from the middle of light `i`, in lengths of `way`; 1e6 where
// nothing does.
float phFirstAlong(int i, float3 way)
{
    const float first = phPixelAlong(i, way).first;
    return first < 1e6 ? first / phSightOf(i, way).ahead : first;
}

// How much of a surface light is not hidden from `worldPos`, from the one map
// its middle has. What is found there at a share f of the way to the lit point
// hides the place o of the light from it when the map has it at o * (1 - f) / f
// from the lit point. So: what is there that may hide some of it, how far away
// it is on the whole, and how much of the light it then hides (Fernando,
// "Percentage-Closer Soft Shadows", 2005).
//
// `shape` is its surface from `worldPos`, or a bulb's as it looks from there.
float phAreaShadow(int i, PhAreaShape shape, float3 worldPos, float3 facet)
{
    const float3 way = -shape.middle;
    const PhMapSight sight = phSightOf(i, way);
    const float ahead = sight.ahead;
    if (phLooksAllRound(i) && ahead >= max(phAllRoundReach(i), 0.01))
        return 1.0;

    // The map knows nothing smaller than a pixel of it, here in metres.
    const float pixel = sight.pixel;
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
        const float share = phFirstAlong(i, to);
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
        open += phFirstAlong(i, to) >= surface * (1.0 - bias) ? 1.0 : 0.0;
    }
    return open / kTaps;
}

// How many maps a directional light has for this view, 0 with one for all.
int phCascadesOf(int i)
{
    return (int)lightDirectionKind(i).w == PH_LIGHT_DIRECTIONAL ? (int)lightSpot(i).x : 0;
}

// The first of them, and so the finest, that has a place no further out than
// `most` of the way to its edge; -1 for none. `at` is the place in the map of
// all.
int phCascadeAt(int i, float2 at, float most)
{
    const int count = phCascadesOf(i);
    for (int k = 0; k < count; ++k)
    {
        const float3 part = lightCascade(i, k);
        if (all(abs(at * part.z + part.xy) < most))
            return k;
    }
    return -1;
}

// The way the triangle being drawn faces, or away from it. Not to be asked for
// within a loop or a branch, where neighbouring pixels may not go along.
float3 phFacet(float3 worldPos)
{
    const float3 normal = cross(ddx(worldPos), ddy(worldPos));
    const float size = length(normal);
    return size > 0.0 ? normal / size : float3(0.0, 1.0, 0.0);
}

// Whether no thing is between a light with a shadow map and a place that is on
// no surface. One tap: for those who look at several places.
bool phShines(int i, float3 world)
{
    PhDepthMapLookup lookup;
    if (phLooksAllRound(i))
        lookup = phPointShadowLookup(i, world);
    else if (phCascadesOf(i) > 0)
    {
        const float3 all = mul(lightShadowViewProjection(i), float4(world, 1.0)).xyz;
        const int k = phCascadeAt(i, all.xy, 0.99);
        if (k < 0)
            return true;
        const float3 part = lightCascade(i, k);
        lookup = phDepthMapFromClip(float4(all.xy * part.z + part.xy, all.z, 1.0),
                                    phTileBeside(lightShadowTile(i).xyz, k, 2));
    }
    else
        lookup = phDepthMapProject(lightShadowViewProjection(i), world, lightShadowTile(i).xyz);
    return !lookup.inside ||
           lookup.depth - 0.0004 <= shadowAtlasMap.SampleLevel(shadowAtlasSmp, lookup.uv, 0).r;
}

// How far along light `i` a place is: metres from it, or of the world along its
// way if all of it goes one way.
float phAlongLight(int i, float3 worldPos)
{
    const float4 heading = lightDirectionKind(i);
    return (int)heading.w == PH_LIGHT_DIRECTIONAL
               ? dot(worldPos, heading.xyz)
               : length(worldPos - lightPositionRange(i).xyz);
}

// Which of a light's views of the smoke and the particles on its way a place is
// in, and where in that, 0 to 1; false where none goes.
bool phOnTheWay(int i, float3 worldPos, out float2 local, out int view)
{
    view = 0;
    if (phLooksAllRound(i))
    {
        const PhCubeFaceHit hit = phCubeFaceOf(worldPos - lightPositionRange(i).xyz);
        local = hit.local;
        view = (int)hit.face;
        return true;
    }
    const PhDepthMapLookup lookup =
        phDepthMapProject(lightShadowViewProjection(i), worldPos, float3(0.0, 0.0, 1.0));
    local = lookup.local;
    return lookup.inside;
}

// What is left of light that `upTo` hide up to the ends of four parts of its
// way, `part` of 0 to 4 on: between those it is as thick everywhere.
float phThroughParts(float4 upTo, float part)
{
    const float4 before = float4(0.0, upTo.xyz);
    const int which = min((int)part, 3);
    return exp(-lerp(before[which], upTo[which], part - which));
}

// What the smoke between leaves of light `i` at `worldPos`: 1 where there is
// none (smoke_shadow.frag.hlsl).
float phThroughSmoke(int i, float3 worldPos)
{
    const float4 tile = lightSmokeTile(i);
    if (tile.w < 0.5)
        return 1.0;
    const float4 reach = lightSmokeReach(i);
    const float part = saturate((phAlongLight(i, worldPos) - reach.x) * reach.y) * 4.0;
    float2 local;
    int view;
    if (part <= 0.0 || !phOnTheWay(i, worldPos, local, view))
        return 1.0;
    const float2 uv = tile.xy + (phTileAt((float)view, tile.w) +
                                 clamp(local, reach.z, 1.0 - reach.z)) * tile.z;
    return phThroughParts(cookieAtlasMap.SampleLevel(cookieAtlasSmp, uv, 0), part);
}

// Likewise what the particles leave. Where they begin and end is another at each
// pixel (particle_shadow_put.frag.hlsl), so what is left is worked out for four of
// them, and not what it is worked out from put together.
//
// `size` is that of a particle there, 0 for all else. It is not in its own way:
// what counts is what lies a whole part of the way before it.
float phThroughParticles(int i, float3 worldPos, float size)
{
    const float4 tile = lightParticleTile(i);
    float2 local;
    int view;
    if (tile.w < 0.5 || !phOnTheWay(i, worldPos, local, view))
        return 1.0;
    float2 whole;
    cookieAtlasMap.GetDimensions(whole.x, whole.y);
    const float edge = round(tile.z * whole.x);
    const float2 corner = round(tile.xy * whole);
    // The ends are in the other half of the tile.
    const float2 parts = corner + phTileAt((float)view, tile.w) * edge;
    const float2 ends = corner + phTileAt(view + 0.5 * tile.w * tile.w, tile.w) * edge;
    const float2 at = local * edge - 0.5;
    const float2 first = floor(at);
    const float2 share = at - first;
    const float along = phAlongLight(i, worldPos);
    // A half holds the ends by about as much.
    const float metres = size > 0.0 ? along - 0.5 * size - 0.001 * abs(along) : along;
    float sum = 0.0;
    for (int k = 0; k < 4; ++k)
    {
        const float2 step = float2(k & 1, k >> 1);
        const float2 pixel = clamp(first + step, 0.0, edge - 1.0);
        const float2 weight = lerp(1.0 - share, share, step);
        const float2 end = cookieAtlasMap.Load(int3(ends + pixel, 0)).xy;
        float left = 1.0;
        if (end.y > end.x)
        {
            const float part = saturate((metres - end.x) / (end.y - end.x)) * 4.0 -
                               (size > 0.0 ? 1.0 : 0.0);
            if (part > 0.0)
                left = phThroughParts(cookieAtlasMap.Load(int3(parts + pixel, 0)), part);
        }
        sum += left * weight.x * weight.y;
    }
    return sum;
}

// Both.
float phThroughAir(int i, float3 worldPos)
{
    return phThroughSmoke(i, worldPos) * phThroughParticles(i, worldPos, 0.0);
}

// By how much more what is lit at a low angle may be behind what its map has, in
// pixels of that: smooth shading lights what the triangles there turn away from
// the light.
float phTurnedAway(float NdotL)
{
    return 8.0 * pow(1.0 - saturate(NdotL), 5.0);
}

// phPastThings' for light that all goes one way, from the map in `tile` of a
// `part` (lightCascade) of all of it. `at` is the place in the map of all.
float phPastParallel(int i, float3 at, float3 part, float3 tile, float NdotL, float3 facet,
                     float2 turn)
{
    const float4x4 view = lightShadowViewProjection(i);
    const float pixels = round(tile.z / shadowParams.x);
    // Of the map of all, by metres across and along.
    const float across = length(view[0].xyz);
    const float deep = length(view[2].xyz);
    const float pixel = 2.0 / (across * part.z * pixels);
    // The lit surface goes on as it is there: by how much deeper it is for each
    // step to the right and up in the map of all.
    const float faces = dot(view[2].xyz, facet) / deep;
    const float steep = faces < 0.0 ? min(faces, -0.05) : max(faces, 0.05);
    const float2 slope = -float2(dot(view[0].xyz, facet), dot(view[1].xyz, facet)) *
                         (deep / (across * across * steep));
    const float bias = 2e-6 + deep * pixel * phTurnedAway(NdotL);
    // A step before it, along the way it faces, is what is asked about.
    const float surface = at.z - 0.5 * pixel * deep / abs(steep);
    const float2 spot = at.xy * part.z + part.xy;
    const float2 here = float2(spot.x + 1.0, 1.0 - spot.y) * 0.5 * pixels;
    const float wide = lightSpot(i).w;

    float2 radius = (float2)0.0; // in pixels
    if (wide > 0.0)
    {
        // What may be in the way is at most as far off as the map begins, and
        // hides some of the light from as far to the side as that is wide.
        const float most = max(at.z / deep * wide / pixel, 1.5);
        const int kLooks = 24;
        float found = 0.0;
        float sum = 0.0;
        for (int k = 0; k < kLooks; ++k)
        {
            float2 place;
            sincos((k * 0.61803399 + turn.y) * 6.28318530718, place.y, place.x);
            const float aside = max(1.5, most * pow((k + turn.x) / kLooks, 3.0));
            const float2 tap = clamp(floor(here + place * aside), 0.0, pixels - 1.0) + 0.5;
            const float2 off = float2(tap.x - here.x, here.y - tap.y) * (2.0 / (pixels * part.z));
            const float mapped = shadowAtlasMap.SampleLevel(
                shadowAtlasSmp, tile.xy + tap * shadowParams.x, 0).r;
            const float before = surface + dot(off, slope) - mapped;
            // How wide the light is from there, here.
            const float shade = before / deep * wide / pixel;
            if (before <= bias || aside > 1.1 * max(shade, 1.5))
                continue;
            sum += shade;
            found += 1.0;
        }
        if (found < 0.5)
            return 1.0;
        radius = max(sum / found, 1.5);
    }

    // No wider than a pixel or so is what the nine next to it say.
    const bool spread = radius.x > 1.5;
    const int kTaps = spread ? 32 : 9;
    float lit = 0.0;
    for (int k = 0; k < kTaps; ++k)
    {
        float2 step = float2(k % 3 - 1, k / 3 - 1);
        if (spread)
        {
            sincos(frac(k * 0.61803399 + turn.y) * 6.28318530718, step.y, step.x);
            step *= radius * sqrt((k + turn.x) / kTaps);
        }
        // The middle of a pixel, where the map says exactly what is there.
        const float2 tap = clamp(floor(here + step), 0.0, pixels - 1.0) + 0.5;
        const float2 off = float2(tap.x - here.x, here.y - tap.y) * (2.0 / (pixels * part.z));
        const float mapped =
            shadowAtlasMap.SampleLevel(shadowAtlasSmp, tile.xy + tap * shadowParams.x, 0).r;
        lit += surface + dot(off, slope) - bias <= mapped ? 1.0 : 0.0;
    }
    return lit / kTaps;
}

// phPastThings' for a directional light.
float phPastAllAlong(int i, float3 worldPos, float NdotL, float3 facet)
{
    const float3 at = mul(lightShadowViewProjection(i), float4(worldPos, 1.0)).xyz;
    const float3 tile = lightShadowTile(i).xyz;
    // Outside what the light's map covers, so nothing is known to occlude it.
    if (at.z < 0.0 || at.z > 1.0)
        return 1.0;
    const float2 turn = lightSpot(i).w > 0.0 ? phAnyTwo(worldPos) : (float2)0.0;
    const int count = phCascadesOf(i);
    int first = 0;
    float next = 0.0; // the share of the map after that
    if (count > 0)
    {
        // Near its edge a map goes over into the next one, and the last into light.
        first = phCascadeAt(i, at.xy, 0.99);
        if (first < 0)
            return 1.0;
        const float3 part = lightCascade(i, first);
        const float2 off = abs(at.xy * part.z + part.xy);
        next = saturate((max(off.x, off.y) - 0.89) * 10.0);
    }
    else if (any(abs(at.xy) > 1.0))
        return 1.0;

    const bool isLast = first + 1 >= count;
    const int maps = next > 0.0 && !isLast ? 2 : 1;
    float lit = isLast ? next : 0.0;
    [loop] for (int k = 0; k < maps; ++k)
    {
        float3 part = float3(0.0, 0.0, 1.0);
        float3 place = tile;
        if (count > 0)
        {
            part = lightCascade(i, first + k);
            place = phTileBeside(tile, first + k, 2);
        }
        lit += (k == 0 ? 1.0 - next : next) *
               phPastParallel(i, at, part, place, NdotL, facet, turn);
    }
    return lit;
}

// How much of light `i` the things between let get to `worldPos`.
float phPastThings(int i, float3 worldPos, float NdotL, float3 facet)
{
    if (lightShadowTile(i).w < 0.5)
        return 1.0;
    if ((int)lightDirectionKind(i).w == PH_LIGHT_DIRECTIONAL)
        return phPastAllAlong(i, worldPos, NdotL, facet);

    const float3 way = worldPos - lightPositionRange(i).xyz;
    const PhMapSight sight = phSightOf(i, way);
    // Outside what the light's map covers, so nothing is known to occlude it.
    if (phLooksAllRound(i))
    {
        if (sight.ahead <= 1e-6 || sight.ahead >= max(phAllRoundReach(i), 0.01))
            return 1.0;
    }
    else if (!phDepthMapProject(lightShadowViewProjection(i), worldPos,
                                lightShadowTile(i).xyz).inside)
        return 1.0;

    const float3 aside = normalize(abs(way.y) < 0.9 * length(way)
                                       ? cross(way, float3(0.0, 1.0, 0.0))
                                       : cross(way, float3(1.0, 0.0, 0.0)));
    const float3 other = normalize(cross(way, aside));
    const float bulb = lightSpot(i).w;
    const int kind = (int)lightDirectionKind(i).w;
    const bool isBulb = bulb > 0.0 && (kind == PH_LIGHT_POINT || kind == PH_LIGHT_SPOT);
    if (isBulb || phIsAreaLight(i))
    {
        PhAreaShape shape = phAreaOf(i, worldPos);
        if (isBulb)
        {
            // A ball looks like a disk from everywhere.
            shape.across = aside * bulb;
            shape.up = other * bulb;
            shape.facing = normalize(way);
            shape.round = true;
            shape.bothWays = false;
        }
        return phAreaShadow(i, shape, worldPos, facet);
    }

    // A step before it, along the way it faces, is what is asked about; and what
    // its map has at a pixel is held against where the lit surface, going on as
    // it is here, is there. That needs no more room to be sure of itself the
    // lower the light falls.
    const float side = dot(way, facet) < 0.0 ? 1.0 : -1.0;
    const float3 before = way + facet * (side * 0.5 * sight.pixel);
    const float along = dot(before, facet);
    // The light goes along the surface.
    if (along * side >= 0.0)
        return 1.0;
    const float bias = 2e-4 + sight.pixel / sight.ahead * phTurnedAway(NdotL);
    float lit = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            const PhMapPixel pixel =
                phPixelAlong(i, before + (aside * x + other * y) * sight.pixel);
            // 1 by how far along the surface is there, and not all too far.
            const float surface =
                max(dot(pixel.way, facet) / along, 0.05 / sight.ahead);
            lit += pixel.first * surface >= 1.0 - bias ? 1.0 : 0.0;
        }
    return lit / 9.0;
}

// How dark shadows are to be.
float phAsDark(float past)
{
    return shadowParams.y < 1.0 ? lerp(1.0, past, saturate(shadowParams.y)) : past;
}

// phShadowFactor on the side of a sheet that is not seen, where all that the view
// knows of is the sheet.
float phShadowBehind(int i, float3 worldPos, float NdotL, float3 facet)
{
    if (shadowParams.y <= 0.0)
        return 1.0;
    float past = phPastThings(i, worldPos, NdotL, facet);
    if (past > 0.0)
        past *= phThroughAir(i, worldPos);
    return phAsDark(past);
}

// What the view itself says is in the way of light `i` on the side that is seen:
// no more than that gets there, whatever phShadowBehind says.
float phShadowSeen(int i)
{
    return i == (int)shadowParams.z - 1 ? phAsDark(phContact) : 1.0;
}

// How much of light `i` reaches `worldPos`: 1 fully lit, 0 fully shadowed.
// A light with no shadow map returns 1, so the caller multiplies
// unconditionally. `facet` is phFacet's.
float phShadowFactor(int i, float3 worldPos, float NdotL, float3 facet)
{
    return min(phShadowBehind(i, worldPos, NdotL, facet), phShadowSeen(i));
}

// phShadowBehind's for what is shaded so finely that no one place shows, the
// strands of a fur: of the four pixels next to it, however large the light is.
// Much shorter, which for that many is what counts.
float phShadowCoarse(int i, float3 worldPos)
{
    const float4 tile = lightShadowTile(i);
    if (shadowParams.y <= 0.0 || tile.w < 0.5)
        return 1.0;
    float past = 1.0;
    if ((int)lightDirectionKind(i).w == PH_LIGHT_DIRECTIONAL)
    {
        const float4x4 view = lightShadowViewProjection(i);
        const float3 at = mul(view, float4(worldPos, 1.0)).xyz;
        float3 part = float3(0.0, 0.0, 1.0), place = tile.xyz;
        if (phCascadesOf(i) > 0)
        {
            const int k = phCascadeAt(i, at.xy, 0.99);
            if (k < 0)
                return 1.0;
            part = lightCascade(i, k);
            place = phTileBeside(tile.xyz, k, 2);
        }
        const float2 spot = at.xy * part.z + part.xy;
        if (at.z < 0.0 || at.z > 1.0 || any(abs(spot) > 1.0))
            return 1.0;
        const float pixels = round(place.z / shadowParams.x);
        const float2 here = float2(spot.x + 1.0, 1.0 - spot.y) * 0.5 * pixels - 0.5;
        const float2 first = floor(here), share = here - first;
        // As much deeper as a pixel is wide.
        const float surface = at.z - 2e-6 - 2.0 * length(view[2].xyz) /
                                                (length(view[0].xyz) * part.z * pixels);
        past = 0.0;
        for (int k = 0; k < 4; ++k)
        {
            const float2 step = float2(k & 1, k >> 1);
            const float2 tap = clamp(first + step, 0.0, pixels - 1.0) + 0.5;
            const float2 weight = lerp(1.0 - share, share, step);
            past += surface <= shadowAtlasMap.SampleLevel(
                                   shadowAtlasSmp, place.xy + tap * shadowParams.x, 0).r
                        ? weight.x * weight.y
                        : 0.0;
        }
    }
    else
    {
        const float3 way = worldPos - lightPositionRange(i).xyz;
        const PhMapSight sight = phSightOf(i, way);
        if (phLooksAllRound(i)
                ? sight.ahead <= 1e-6 || sight.ahead >= max(phAllRoundReach(i), 0.01)
                : !phDepthMapProject(lightShadowViewProjection(i), worldPos, tile.xyz).inside)
            return 1.0;
        const PhMapPixel pixel = phPixelAlong(i, way);
        const float further = dot(pixel.way, way) / dot(way, way);
        past = pixel.first * further >= 1.0 - 2e-4 - sight.pixel / sight.ahead ? 1.0 : 0.0;
    }
    if (past > 0.0)
        past *= phThroughAir(i, worldPos);
    return lerp(1.0, past, shadowParams.y);
}

struct PhLightSample
{
    float3 L;         // surface -> light, normalized; the middle of one with a size
    float wide;       // the tangent of half the angle it is seen across; of a
                      // surface light 0, for its shape is reckoned with
    float3 radiance;  // colour * intensity * attenuation
    // Of a surface light only: what each of its points sends, without its
    // picture, how much of it there is to see, and phAreaSide.
    float3 shine;
    float spread;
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
    const float range = max(lightPositionRange(i).w, 1e-4);
    const float ratio = dot(off, off) / (range * range);
    const float window = saturate(1.0 - ratio * ratio);
    if (window <= 0.0)
        return false;
    const float3 flux = phAreaFlux(shape, result.side);
    const float much = length(flux);
    if (much < 1e-7)
        return false;
    result.L = flux / much;
    result.shine = lightColorIntensity(i).rgb *
                   (lightColorIntensity(i).a * window * window);
    result.spread = much;
    result.radiance =
        result.shine * much *
        phAreaPicture(i, phAreaPlaceOf(shape.middle, shape.across, shape.up, flux));
    return true;
}

// Resolve light `i` at `worldPos`. Returns false when it cannot reach the
// point at all (outside its range, or behind a spot cone), so the caller can
// skip the BRDF entirely.
bool phSampleLight(int i, float3 worldPos, out PhLightSample result)
{
    result.L = float3(0.0, 1.0, 0.0);
    result.wide = 0.0;
    result.radiance = (float3)0.0;
    result.shine = (float3)0.0;
    result.spread = 0.0;
    result.side = 0.0;

    int kind = (int)lightDirectionKind(i).w;
    if (phIsAreaLight(i))
        return phSampleArea(i, worldPos, result);
    if (kind == PH_LIGHT_DECAL)
        return false;
    float attenuation = 1.0;

    if (kind == PH_LIGHT_DIRECTIONAL)
    {
        result.L = normalize(-lightDirectionKind(i).xyz);
        result.wide = lightSpot(i).w;
    }
    else
    {
        float3 toLight = lightPositionRange(i).xyz - worldPos;
        float distSq = dot(toLight, toLight);
        if (distSq < 1e-8)
            return false;
        float dist = sqrt(distSq);
        result.L = toLight / dist;
        if (kind == PH_LIGHT_POINT || kind == PH_LIGHT_SPOT)
            result.wide = lightSpot(i).w / dist;

        // Inverse square, windowed smoothly to zero at `range` so a light has
        // bounded influence. The +1 keeps the near field finite instead of
        // blowing up as the distance approaches zero.
        float range = max(lightPositionRange(i).w, 1e-4);
        float ratio = distSq / (range * range);
        float window = saturate(1.0 - ratio * ratio);
        // One given in candela has none, and ends where the bulb begins, or a
        // centimetre off.
        const bool strict = (kind == PH_LIGHT_POINT || kind == PH_LIGHT_SPOT) &&
                            lightSpot(i).z > 0.5;
        const float bulb = max(lightSpot(i).w, 0.01);
        attenuation = (window * window) /
                      (strict ? max(distSq, bulb * bulb) : distSq + 1.0);
        if (attenuation <= 0.0)
            return false;

        if (kind == PH_LIGHT_PANORAMIC)
        {
            // No frustum to fall inside or outside of: every direction from
            // here is somewhere in the image, or nowhere at all. The matrix
            // turns the world direction into the projector's own frame, since
            // a layout is written about an up axis.
            float3 local = normalize(mul((float3x3)lightFrustum(i), -toLight));
            int layout = (int)lightSpot(i).z;
            if (!phEnvDirectionCovered(local, layout))
                return false;
            if (lightCookieTile(i).w > 0.5)
            {
                float2 imageUv = phEnvDirectionToUv(local, layout);
                float2 uv = lightCookieTile(i).xy +
                            saturate(imageUv) * lightCookieTile(i).z;
                float4 image = cookieAtlasMap.SampleLevel(cookieAtlasSmp, uv, 0);
                result.radiance = phCookieRadiance(i, image);
                result.radiance *= lightColorIntensity(i).rgb *
                                   lightColorIntensity(i).a * attenuation;
                result.L = normalize(toLight);
                return true;
            }
        }
        else if (kind == PH_LIGHT_PROJECTOR)
        {
            // A rectangle, not a cone: the frustum's own matrix says what is
            // covered, and where in the image each covered point falls.
            PhDepthMapLookup lookup = phDepthMapProject(
                lightFrustum(i), worldPos, lightCookieTile(i).xyz);
            if (!lookup.inside)
                return false;
            // Through the lens: which pixel of the picture lands here, if
            // any does -- with or without an image, the lens decides what
            // is lit.
            float2 picture;
            if (!phBendToPicture(lookup.local, lightBendFrame(i),
                                 lightBendPixel(i), lightBendRadial(i),
                                 lightBendRational(i), picture))
                return false;
            if (lightCookieTile(i).w > 0.5)
            {
                float2 cookieUv = lightCookieTile(i).xy +
                                  picture * lightCookieTile(i).z;
                float4 image = cookieAtlasMap.SampleLevel(cookieAtlasSmp,
                                                          cookieUv, 0);
                result.radiance = phCookieRadiance(i, image);
                result.radiance *= lightColorIntensity(i).rgb *
                                   lightColorIntensity(i).a * attenuation;
                result.L = normalize(toLight);
                return true;
            }
        }
        else if (kind == PH_LIGHT_SPOT)
        {
            float cosAngle = dot(normalize(lightDirectionKind(i).xyz), -result.L);
            float cosOuter = lightSpot(i).x;
            float cosInner = lightSpot(i).y;
            float cone = saturate((cosAngle - cosOuter) /
                                  max(cosInner - cosOuter, 1e-4));
            if (cone <= 0.0)
                return false;
            // Squared so the cone edge falls off smoothly rather than linearly.
            attenuation *= cone * cone;
        }
    }

    result.radiance = lightColorIntensity(i).rgb * lightColorIntensity(i).a *
                      attenuation;
    return true;
}

// The alpha of a highlight of it: a mirror shows the light itself, as wide and as
// bright as it is, and what is rough blurs that.
float2 phAlphaOf(PhLightSample light, float2 alpha)
{
    // A mirror turned by half as much sends it the same way.
    const float blur = 0.5 * light.wide;
    return light.wide > 0.0 ? min(sqrt(alpha * alpha + blur * blur), 1.0) : alpha;
}

// How much of a sampled light's radiance falls on a surface facing along `N`: the
// cosine, or of a surface light, some of which may be below the horizon, what
// comes to the same.
float phFalling(int i, float3 worldPos, float3 N, PhLightSample light)
{
    if (!phIsAreaLight(i))
        return max(dot(N, light.L), 0.0);
    if (light.spread <= 0.0)
        return 0.0;
    return phAreaOnto(phAreaOf(i, worldPos), light.side, N) / light.spread;
}

// phFalling on a surface facing along `N`, on one along `other` and on the far
// side of the first; of the last two only what is asked for.
float3 phFallingOnAll(int i, float3 worldPos, float3 N, float3 other, bool onOther,
                      bool onFar, PhLightSample light)
{
    float3 all = (float3)0.0;
    [loop] for (int k = 0; k < 3; ++k)
    {
        if (k == 1 ? !onOther : k == 2 && !onFar)
            continue;
        const float much =
            phFalling(i, worldPos, k == 0 ? N : k == 1 ? other : -N, light);
        if (k == 0)
            all.x = much;
        else if (k == 1)
            all.y = much;
        else
            all.z = much;
    }
    return all;
}

// Of what each point of a surface light sends, how much a lobe mirrors.
float3 phAreaShone(int i, PhAreaShape shape, float side, float3 N, float3 V,
                   PhAreaLobe lobe)
{
    PhAreaPlace place;
    const float much = phAreaMirrored(shape, side, N, V, lobe, place);
    return phAreaPicture(i, place) * much;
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
