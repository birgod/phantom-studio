#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhCookieAtlas.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhParticleShadows.hpp"
#include "render/PhShadowAtlas.hpp"
#include "render/PhSmokeShadows.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuTexture;

// Everything a frame's light sources need drawn before anything is shaded: a
// depth map of the scene from where each one stands, and the current frame of
// each image one projects. Lamps and projectors want the same two things, so
// one baker serves both and they share one atlas apiece.
//
// Nothing here knows what a node is. The caller flattens its sources into
// PhLightMapSource and implements PhDepthDrawSink; what comes back is where
// each source's things landed, which is all the shading needs.

// What one source wants baked.
struct PhLightMapSource {
  // One matrix per depth map. Empty when the source casts no shadow and
  // occludes nothing; six when it looks in every direction.
  std::vector<PhMatrix4f> depthViews;
  // How many pixels each is across (PhShadowAtlas).
  int depthSize = PhShadowAtlas::MapSize;
  // More than 0 for one whose maps are of parts of what `depthViews` has, and
  // others for each view of the scene: they get their room here, and are drawn
  // by bakeCascades().
  int cascades = 0;
  // The layers of what is in them, for the sink.
  uint32_t layers = 0xffffffffu;
  // The image the source projects, or null when it projects none.
  PhGpuTexture *cookie = nullptr;
  // Whether it shines from a surface that shows the image (PhAreaPicture), and
  // that is a disk.
  bool isSurface = false;
  bool isRound = false;
  // What a decal has besides the image, or null; read as they are. One is seen
  // from afar as well, so all of its images are made smaller too.
  std::array<PhGpuTexture *, 2> details{};
  bool isDecal = false;
  // Of one that smoke and particles get in the way of, as well as things.
  std::optional<PhSmokeLight> throughSmoke;
};

// Where a source's things ended up, as xy = tile origin in uv, z = its extent.
// A source can be given no tile at all -- the atlas has a bounded size --
// and is then shaded as if it had asked for none, rather than left reading
// whatever else is in that corner of the texture.
struct PhLightMapPlacement {
  PhVector3f depthTile = PhVector3f(0.0f, 0.0f, 0.0f);
  PhVector3f cookieTile = PhVector3f(0.0f, 0.0f, 0.0f);
  // The first depth view's matrix, which is how shading looks a surface up for
  // a source with one map. A source with six derives each from its own
  // position and reads only the rectangle, which is that of the first: the
  // others are beside and below it (mapsAcross).
  PhMatrix4f depthView = PhMatrix4f::Identity();
  int depthSize = 0; // pixels across a map
  bool hasDepth = false;
  bool hasCookie = false;
  // Whether the image in the tile is linear light (its source was a float
  // texture, phHoldsLinearLight) rather than a picture for display.
  bool cookieLinear = false;
  // Of its details; an extent of 0 where there is none.
  std::array<PhVector3f, 2> detailTiles = {PhVector3f(0.0f, 0.0f, 0.0f),
                                           PhVector3f(0.0f, 0.0f, 0.0f)};
  PhSmokeTile smoke;
  PhSmokeTile particles;
};

// One of the things that may be in a depth map.
struct PhDepthCaster {
  // The same for as long as it is there, and no other's.
  uint64_t id = 0;
  // A hash of exactly what drawDepth would rasterize of it: a map in which none
  // of these is another than when it was drawn stays as it is.
  uint64_t signature = 0;
  // About how many triangles that is.
  uint32_t triangles = 0;
  // The sink's own, to find it by.
  uint32_t index = 0;
};

// How the baker draws the scene into a tile. The caller owns the traversal;
// the baker owns the target, the viewport and the render pass.
class PH_API PhDepthDrawSink {
public:
  virtual ~PhDepthDrawSink() = default;

  // Everything that occludes in one of `layers` and that `viewProjection` may
  // see, into `out`, which is empty.
  virtual void collectCasters(const PhMatrix4f &viewProjection, uint32_t layers,
                              std::vector<PhDepthCaster> &out) = 0;

  // Draw `casters`, of those collectCasters() gave in the same bake, seen
  // through `viewProjection`, into the pass the baker has already opened,
  // `size` pixels across and down.
  virtual void drawDepth(PhGpuCommandBuffer &commandBuffer,
                         const PhMatrix4f &viewProjection, int size,
                         std::span<const PhDepthCaster> casters) = 0;
};

class PH_API PhLightMapBaker {
public:
  // How many of `count` maps of one source are side by side. Six lie three by
  // two, as phCubeMapTile in depthmap.hlsli has them, and the cascades two by
  // two.
  static int mapsAcross(int count) {
    return count > 4 ? 3 : std::min(count, 2);
  }

  PhLightMapBaker();
  ~PhLightMapBaker();

  PhLightMapBaker(const PhLightMapBaker &) = delete;
  PhLightMapBaker &operator=(const PhLightMapBaker &) = delete;

  // Place every source, blit the images, and rasterize the depth maps the atlas
  // does not hold already. `out` is resized to `sources`.
  // Opens its own render passes, so it must run outside any.
  //
  // Where only some of what is in a map moved, and the rest is much, that rest
  // is kept as a map of its own: put back, and what moved drawn over it.
  //
  // Cheap to call repeatedly: the maps depend on the geometry and on the
  // viewpoints, not on the camera looking at them, so the several views of one
  // frame -- and consecutive frames in which nothing moved -- reuse what is
  // already in the atlas. The smoke and the particles are drawn each time, as
  // the images are: they are never still.
  void bake(PhGpuCommandBuffer &commandBuffer,
            const std::vector<PhLightMapSource> &sources,
            PhDepthDrawSink &geometry, std::vector<PhLightMapPlacement> &out,
            std::span<const PhSmokeCaster> smokes = {},
            std::span<const PhParticleCaster> particles = {});

  // The maps of the view that is drawn next into the room of source `source` of
  // the last bake(), which had `cascades`. As bake() itself: outside any pass,
  // and what is there already is not drawn again.
  bool bakeCascades(PhGpuCommandBuffer &commandBuffer, size_t source,
                    std::span<const PhMatrix4f> views,
                    PhDepthDrawSink &geometry);

  // Point a frame's lighting at what was baked. The textures, their samplers
  // and the atlas's shape are all read from the same place they were written,
  // so a view cannot describe an atlas the bake did not produce.
  void applyTo(PhFrameLighting &lighting) const;

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
