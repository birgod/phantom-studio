#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhShadowAtlas.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <array>
#include <cstdint>

class PhGpuTexture;

// Anything that puts light into the scene.
//
// A lamp and a video projector are both this. They differ in the shape of what
// they emit -- a cone, a rectangular frustum carrying an image -- not in what
// the renderer has to do with them: collect them, give each a tile of the
// shadow atlas to see the scene from, and shade every surface with all of them.
//
// Collecting through the base rather than through each concrete type is what
// lets a plugin add a light source with no change here, and is why a projector
// set to light needs no pass of its own.
//
// A decal (PhDecalComponent3d) is one of them though it gives no light: it
// wants what a projector does, its pictures where every surface finds them.
class PH_API PhLightSource3d : public PhComponent3d {
public:
  // Resolve against the node's world transform. False when this source cannot
  // light anything right now -- nothing would reach a surface, or it is set to
  // some other mode -- so the collector drops it instead of spending one of the
  // shader's slots on it.
  virtual bool getLightData(PhLightRenderData &out) const = 0;

  // Whether it needs a depth map of the scene from where it stands: a light
  // that casts shadows, or a projector, which is always occluded by what is in
  // front of it. Asked even of sources that light nothing, because a projector
  // showing its image as a decal still must not paint through walls.
  virtual bool wantsDepthMap() const = 0;

  // Where its depth map is rendered from, as world -> clip. `sceneBounds` is
  // there for the sources that have no position of their own -- a directional
  // light is a direction and nothing else, so its projection can only be fitted
  // around whatever the scene contains.
  // How many maps it needs. One for anything with a direction; six for a point
  // light, which shines everywhere and so has to see everywhere.
  virtual uint32_t depthMapCount() const { return 1; }

  virtual bool getDepthMapMatrix(const PhAABB &sceneBounds, uint32_t index,
                                 PhMatrix4f &out) const = 0;

  // How many pixels each is across, where the atlas has room for it
  // (PhShadowAtlas).
  virtual int depthMapSize() const { return PhShadowAtlas::MapSize; }

  // How many maps there are for each view of the scene instead, of parts of the
  // one getDepthMapMatrix() says, and how far off they still are; 0 for none.
  virtual int depthMapCascades(float &distance) const { return 0; }

  // The image it projects, or null when it emits plain light. Sampled once per
  // frame into the scene's cookie atlas, so a live source -- a video, a camera
  // feed -- shows its current frame.
  virtual PhGpuTexture *cookieTexture() const { return nullptr; }

  // What a decal shows besides: a normal map, and one of roughness and
  // metalness (PhDecalRenderData).
  virtual std::array<PhGpuTexture *, 2> detailTextures() const { return {}; }

  // Decals come after all lights: where there are too many, those are left out.
  virtual bool isDecal() const { return false; }

  // Lower ones first, equal ones in the tree's order: a decal lies on those
  // before it. Of lights it makes no difference.
  virtual int sortingOrder() const { return 0; }

  // Bits: it reaches the nodes in one of these layers (PhNode3d::layer), and
  // only they are in its way.
  uint32_t affects() const { return _affects; }
  void setAffects(uint32_t layers);

private:
  uint32_t _affects = 0xffffffffu;
};
