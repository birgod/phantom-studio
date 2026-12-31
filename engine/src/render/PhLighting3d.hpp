#pragma once

#include "core/PhColor.hpp"
#include "math/PhAABB.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhCubeFace.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhEnvironmentMap.hpp"
#include "render/PhShadowAtlas.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

class PhGpuBuffer;
struct PhSmokeCaster;

enum class PhLightKind : int32_t {
  Directional = 0,
  Point = 1,
  Spot = 2,
  // A projector: a rectangular frustum rather than a cone, and the only kind
  // that carries an image.
  Projector = 3,
  // A projector whose lens covers every direction instead of a frustum -- a
  // fisheye onto a dome, a full surround. Its image is read by direction
  // through the same layout mapping an environment is, so what one writes the
  // other can project.
  PanoramicProjector = 4,
  // Flat surfaces that shine, see PhLightRenderData::halfAcross.
  Rectangle = 5,
  Disk = 6,
  // No light: a picture that is put on what it reaches (PhDecalRenderData).
  // Among the lights, for a shader finds what reaches a place the same way.
  Decal = 7
};

// What a decal makes of the surfaces in its box, which PhLightRenderData's
// frustum takes to -0.5..0.5 each way: x to the right of its picture, y up, z
// the way it is put on. Its colour, its opacity and its picture are the light's
// colour, intensity and cookie.
struct PhDecalRenderData {
  // Tiles as cookieTile is, of a normal map and of one of roughness (green) and
  // metalness (blue). None where the extent is 0.
  PhVector3f normalTile = PhVector3f(0.0f, 0.0f, 0.0f);
  PhVector3f surfaceTile = PhVector3f(0.0f, 0.0f, 0.0f);
  float normalScale = 1.0f;
  float roughness = 0.5f;
  float metalness = 0.0f;
  // How much of its colour, and of its roughness and metalness, it gives.
  float colorWeight = 1.0f;
  float surfaceWeight = 1.0f;
  PhColor emission = PhColor(0.0f, 0.0f, 0.0f, 1.0f); // linear, times luminance
  // Over how much of the way from its middle to its front and back it fades.
  float fade = 0.0f;
  // The cosine of how far a surface may be turned away from it.
  float cosLimit = 0.0f;
};

// How a projector's lens bends what it throws, for the shading. A rasterizer's
// frustum is straight, so the projector's is drawn wider than its picture --
// the light, its depth map and its decal all use the wider one -- and where a
// point falls in that is bent to the pixel of the picture that lands there
// (phBendToPicture in shader/depthmap.hlsli). Brown-Conrady only: what a
// projector calibration measures.
struct PhProjectorLensBend {
  bool bends = false;
  // The wider frame, in ideal coordinates: left, top, width, height.
  float frame[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  // Ideal -> the picture's 0..1: fx / w, fy / h, (cx + 0.5) / w, (cy + 0.5) /
  // h.
  float pixel[4] = {1.0f, 1.0f, 0.0f, 0.0f};
  // k1 k2 p1 p2 k3 k4 k5 k6.
  float coeffs[8] = {};
};

// The bend for a projector with this lens, and the matrix to multiply onto its
// view-projection to draw the wider frame. Not bending, with `overscan` the
// identity, for a lens that bends nothing or that the shading cannot draw.
PH_API PhProjectorLensBend phProjectorLensBend(const PhCameraIntrinsics &lens,
                                               PhMatrix4f &overscan);

// Where the smoke in the way of a light is, in the scene's cookie atlas: a view
// for each of its depth maps (phDrawSmokeShadow).
struct PhSmokeTile {
  PhVector3f place = PhVector3f(0.0f, 0.0f, 0.0f); // xy=the first's, z=extent
  int across = 0;     // how many are side by side; 0 where there is no smoke
  float inset = 0.0f; // half a pixel of a view, as a part of it
  // Metres along the light to where the smoke begins and ends.
  PhVector2f reach = PhVector2f(0.0f, 0.0f);
};

// The maps of a Directional light that are made for one view of the scene, each
// of a part of what one of all of it would show: finer near the eye, coarser
// further off.
struct PhShadowCascades {
  static constexpr int Most = 4;
  int count = 0; // none with 0
  // Where in the map of all a part is: x and y there, in -1..1, times z, and xy
  // on top, are the same in the part's own.
  std::array<PhVector3f, Most> parts{};
};

// A light as the renderer sees it: world space, resolved from the component and
// its node once per view. Nothing here refers back to the scene, so materials
// can read it across the resource boundary.
struct PhLightRenderData {
  PhLightKind kind = PhLightKind::Directional;
  // Of what is drawn, by the layers it is in. For whoever says what each thing
  // is lit by: the shading knows nothing of it.
  uint32_t affects = 0xffffffffu;
  // The way the light travels: the node's forward (+Z) axis, normalized.
  PhVector3f direction = PhVector3f(0.0f, 0.0f, 1.0f);
  PhVector3f position = PhVector3f(0.0f, 0.0f, 0.0f);
  PhColor color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  // Relative radiance multiplier. Point and spot lights additionally fall off
  // as 1/d^2 and are windowed to nothing at `range`; a directional light
  // ignores both position and range. A rectangle or disk is as bright as a
  // point light of the same intensity where it looks small, whatever its size.
  float intensity = 1.0f;
  float range = 10.0f;
  // The intensity is in lux of a directional light, else in candela, for the
  // camera's exposure to scale; and it falls off as 1/d^2 to the letter, where
  // a relative one goes by 1/(d^2 + 1). A surface light always does.
  bool isInUnits = false;
  // Spot cone as cosines, so the shader compares a dot product directly.
  float cosOuter = 0.7071f;
  float cosInner = 0.8660f;
  // Of a rectangle or disk, whose middle `position` is: from there to the
  // middle of two of its sides, in metres. It shines the way of `direction`,
  // at right angles to both, and also the other way when it is two-sided.
  PhVector3f halfAcross = PhVector3f(0.5f, 0.0f, 0.0f);
  PhVector3f halfUp = PhVector3f(0.0f, 0.5f, 0.0f);
  bool twoSided = false;

  // Of a Point or Spot, how far its surface is from its middle in metres; of a
  // Directional, the tangent of half the angle it looks across. Its shadows get
  // softer the further off what throws them is, and its highlight larger. It is
  // as bright as without.
  float size = 0.0f;

  // How far towards a Directional one, in metres, what the view shows is looked
  // through for things in its way that are too small or too near for its map.
  float contact = 0.0f;

  // What the source's shape is expressed in.
  //
  // For a Projector, world -> its clip space: a rectangle is not expressible as
  // a pair of cone angles, and this is the same matrix its depth map is
  // rendered with. For a PanoramicProjector, world -> its own frame, since a
  // layout is defined about an up axis and has to turn with the device.
  PhMatrix4f frustum = PhMatrix4f::Identity();

  // Which layout a PanoramicProjector's image is written in
  // (PhEnvironmentLayout). Meaningless for every other kind.
  int32_t cookieLayout = 0;
  // A Projector's lens, when it bends (frustum is then the wider frame's).
  PhProjectorLensBend lensBend;

  // The image this source projects, as a tile of the scene's cookie atlas:
  // xy = origin in uv, z = extent. Set only once the image is actually in the
  // atlas, so a source whose texture is not ready yet emits plain light rather
  // than sampling whatever else is in that corner.
  bool hasCookie = false;
  PhVector3f cookieTile = PhVector3f(0.0f, 0.0f, 1.0f);
  // Whether the image is linear light already rather than a picture for
  // display, which shading decodes.
  bool cookieLinear = false;

  PhDecalRenderData decal; // of a Decal

  // Shadows. Set only once a depth map has actually been rendered for this
  // light, so a light that asked for shadows but could not get a tile simply
  // lights without them rather than sampling a stale one.
  bool castsShadows = false;
  // World -> this light's clip space, for looking the surface up in its map.
  PhMatrix4f shadowViewProjection = PhMatrix4f::Identity();
  // The light's tile within the shadow atlas, in uv: xy = origin, z = extent.
  // The first of them where it has several (PhLightMapBaker::mapsAcross).
  PhVector3f shadowTile = PhVector3f(0.0f, 0.0f, 1.0f);
  // Of a Directional one whose maps are of parts of what shadowViewProjection
  // shows; none is of all of it then.
  PhShadowCascades cascades;
  PhSmokeTile smoke; // in the way of one that casts
  // Likewise, two views for each depth map (PhParticleShadows); how far they
  // reach is in the second.
  PhSmokeTile particles;
};

// Lights of a view, a bit each.
using PhLightMask = std::array<uint32_t, 8>;
constexpr PhLightMask phAllLights() {
  PhLightMask all{};
  for (uint32_t &word : all)
    word = 0xffffffffu;
  return all;
}

// How much of the light from all round reaches what a view shows
// (PhAmbientOcclusion): x of `texture`, at half the picture's size, with the
// metres along the view it holds for in y.
struct PhOcclusionRenderData {
  PhGpuTexture *texture = nullptr;
  PhGpuSampler *sampler = nullptr;
  PhMatrix4f viewProjection = PhMatrix4f::Identity();
  PhVector3f ahead{0.0f, 0.0f, 1.0f}; // the way the metres are along
  PhVector3f eye{0.0f, 0.0f, 0.0f};
  int width = 0; // the picture's
  int height = 0;
  float radius = 0.0f;
  float direct = 0.0f; // how much of it holds for the lamps too
  // What the view mirrors of itself (PhScreenReflections) is in the same
  // texture, for the PBR shader has no room for another: as large as the
  // picture, with the occlusion, if any, below it.
  bool mirrors = false;
  bool bounces = false; // what light things throw on it (PhBouncedLight), below
  bool occludes = true;
  int firstRow = 0; // of the occlusion
  // Which light of the view it is that z holds how much of there is, for what
  // is close by in its way; -1 for none.
  int contactLight = -1;
};

// How a shader finds the lights of a place in the view (PhLightGrid).
struct PhLightGridView {
  bool isThere = false;
  // A point of the world to x, y and w of the view.
  float rows[3][4] = {};
  // log2(w) * depthScale + depthOffset is which of its depths it is in.
  float depthScale = 0.0f;
  float depthOffset = 0.0f;
};

// Everything a frame is lit by. Collected once per view and handed to every
// material through PhMaterialRenderContext.
struct PhFrameLighting {
  // Those of the scene that light it, in document order.
  static constexpr size_t MaxLights = 256;

  // Borrowed for the length of the frame, as all that follows. The shaders see
  // them once they are in a buffer (PhLightBuffer::fill), and not before.
  std::span<const PhLightRenderData> lights;
  PhGpuBuffer *lightBuffer = nullptr;
  PhLightGridView grid;
  // Which of them light what is drawn: a bit each.
  PhLightMask reaching = phAllLights();
  // How much of their light what is in the way of them keeps from it.
  float shadowStrength = 1.0f;
  PhColor ambient = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  // Of the light from all round, how much gets into a crease goes by what the
  // surface is like (PhAmbientOcclusionSettings::byMaterial).
  bool occludesByMaterial = false;
  // PhSpecularAntialiasSettings::strength.
  float steadiesHighlights = 0.0f;
  // The scene environment, when one is present and resident. Owned by the
  // component; borrowed for the length of the frame. Null means the flat
  // `ambient` is all the indirect light there is.
  const PhEnvironmentRenderData *environment = nullptr;
  // The atlas holding every shadow map this frame, or null when nothing casts.
  PhGpuTexture *shadowAtlas = nullptr;
  PhGpuSampler *shadowSampler = nullptr;
  // The atlas holding every projected image this frame. Never null while the
  // surface shaders run: they declare the sampler unconditionally, so a scene
  // with no cookies binds a blank one.
  PhGpuTexture *cookieAtlas = nullptr;
  PhGpuSampler *cookieSampler = nullptr;
  // Of the view being drawn, or null. Borrowed for the length of it.
  const PhOcclusionRenderData *occlusion = nullptr;
  // What a surface is to a mirrored ray is drawn, in place of its colour
  // (PhScreenReflections).
  bool drawsSeen = false;
  // The light that surfaces it scatters in get is drawn, in place of their
  // colour (PhMaterial3dResource::scattersLight).
  bool drawsGiven = false;
  // What is drawn lies where its texture coordinates say, whichever way round
  // that turns it, and is lit from outside (PhUvCameraComponent3d).
  bool isLaidOut = false;
  // All that is in the way of lights (PhVolumeLight), or null.
  const std::vector<PhSmokeCaster> *smokes = nullptr;
  // One texel of the atlas, in uv, for the filter kernel to step by.
  float shadowTexelSize = 0.0f;
};
static_assert(PhFrameLighting::MaxLights == sizeof(PhLightMask) * 8);

// std140 layout of the fragment LightBlock, shared by every built-in surface
// shader (see shader/lighting.hlsli). Packed once here rather than in each
// material, so the layout and the shader stay in one correspondence. The lights
// themselves are in PhFrameLighting::lightBuffer.
struct PhLightUniformBlock {
  float ambient[4]; // w = 1 PhFrameLighting::occludesByMaterial
  // x = lights in the buffer, y = words of a mask that say something of them,
  // z = where in the buffer the grid's masks are, in bytes, w = 1 with a grid
  int32_t count[4];
  // x=lightingIntensity, y=rotation (radians), z=reflection mip count,
  // w=1 when an environment is bound
  float environment[4];
  // w = PhFrameLighting::steadiesHighlights, as a variance
  float environmentTint[4];
  // x = one atlas texel in uv, y = PhFrameLighting::shadowStrength,
  // z = 1 + PhOcclusionRenderData::contactLight
  float shadowParams[4];
  // A point of the world to x, y and w of the view, and to metres along it.
  float occlusionView[4][4];
  // xy = the picture's size, z = metres, w = how much of it holds for the
  // lamps.
  float occlusionParams[4];
  // x = 1 PhFrameLighting::drawsSeen, 2 PhOcclusionRenderData::mirrors,
  // y = whether there is occlusion, z = its firstRow,
  // w = 1 PhFrameLighting::drawsGiven
  float mirrorParams[4];
  // The room the environment is (PhEnvironmentRenderData::isRoom): the world
  // to it by rows, then xyz = where it was taken from, w = 1 when it is one.
  float environmentRoom[4][4];
  // PhFrameLighting::reaching, and its grid.
  uint32_t reaching[2][4];
  float gridRows[3][4];
  float gridDepths[4]; // x = scale, y = offset, z = 1 with a decal
};
static_assert(sizeof(PhLightUniformBlock) == 336,
              "PhLightUniformBlock must match LightBlock in lighting.hlsli");

// A point light shines everywhere, so its map is six: one 90-degree view down
// each axis, laid out three by two in the atlas.
//
// The six frames are defined here, once, as a basis rather than as a lookAt --
// the shading has to work out which face a surface falls on and where within
// it, and doing that from the same three vectors the map was rendered with is
// what keeps the two from drifting apart. `phPointShadowNear` likewise: both
// sides compute the depth to compare, so both need the same near plane.
constexpr uint32_t PH_POINT_SHADOW_FACES = PhCubeFace::Count;

// The colour of what glows at so many kelvin, linear and as bright as white.
// From 1667 to 25000.
PH_API PhColor phColorOfTemperature(float kelvin);

// How much of a spot's light the cone takes: what to multiply its candela by
// for its lumens.
PH_API float phConeSpread(float cosInner, float cosOuter);

// Whether the light is a surface with a size, and how large it is and how far
// its rim is from its middle; 0 when it is none.
PH_API bool phIsAreaLight(PhLightKind kind);
PH_API float phLightArea(const PhLightRenderData &light);
PH_API float phLightRim(const PhLightRenderData &light);

// tangent / bitangent / normal of face `face`. The view looks along -normal, so
// a surface's depth in that frame is its distance along the normal.
PH_API void phPointShadowFaceBasis(uint32_t face, PhVector3f &tangent,
                                   PhVector3f &bitangent, PhVector3f &normal);

// Near plane for a point light of this range. Small enough not to clip the
// geometry around the light, large enough that the depth still resolves.
inline float phPointShadowNear(float range) {
  return std::max(range, 0.01f) * 0.005f;
}

// Where a source looks from, and how far, expressed as world -> clip: the
// matrix its depth map is rendered with, and the one the shading looks the
// surface back up in.
//
// `bounds` is the scene's extent, which a directional light needs because it
// has no position of its own to derive a projection from. Returns false when no
// sensible projection exists.
PH_API bool phLightViewProjection(const PhLightRenderData &light,
                                  const PhAABB &bounds, PhMatrix4f &out);

// The parts of `whole`, a Directional light's map of all of the scene, that
// `count` maps of `size` pixels each are of for a view through
// `viewProjection`, no further off than `distance`: each a ball round a slice
// of what is seen, that moves by whole pixels, so what stands still does not
// flicker as the eye goes. `views` gets what each is drawn through.
PH_API PhShadowCascades phShadowCascades(const PhMatrix4f &whole,
                                         const PhMatrix4f &viewProjection,
                                         int count, float distance, int size,
                                         std::vector<PhMatrix4f> &views);

// One face of a point light's map, or of a rectangle's or disk's, which is
// taken from its middle. `face` is 0..5; see phPointShadowFaceBasis.
PH_API bool phPointLightViewProjection(const PhLightRenderData &light,
                                       uint32_t face, PhMatrix4f &out);

// Fill `out` from `lighting`. A null `lighting` yields the same block a scene
// with no lights and no ambient would: materials need no separate branch.
PH_API void phPackLighting(const PhFrameLighting *lighting,
                           PhLightUniformBlock &out);
