#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

class PhGpuTexture;
class PhGpuSampler;

// Depth maps rendered from something that shines, packed into one texture. Both
// kinds of viewpoint live here: a light asking what it reaches, and a projector
// asking what it can see.
//
// They are the same question, so they are the same map. One texture rather than
// one per viewpoint: a surface consults every light that shades it and every
// projector that covers it, and a sampler each would put a hard ceiling on the
// count and burn a binding slot per map. A rectangle costs nothing.
class PH_API PhShadowAtlas {
public:
  // The maps are as many of this across as they are asked to be, and lie where
  // it fits a whole number of times.
  static constexpr int Unit = 512;
  // What a map is across unless it is asked otherwise, and at most. The atlas
  // grows with what is in it rather than being subdivided, so a scene does not
  // lose shadow sharpness for having gained a projector.
  static constexpr int MapSize = 1024;
  static constexpr int LargestMap = 4096;
  // The atlas is no larger than this, 36 maps of the usual size. What asks for
  // more than the usual gets less of it where there is no room, and past that
  // the last lights shade without shadows and the last projectors project
  // without occlusion.
  static constexpr int LargestSize = 6 * MapSize;

  // The maps of one source, side by side: map k is in column k % across.
  struct Block {
    int across = 0; // no map at all with 0
    int down = 0;
    int size = MapSize; // of each, a multiple of Unit
  };
  // Where the first of them went, in pixels; no size where there was no room.
  struct Place {
    int x = 0;
    int y = 0;
    int size = 0;
  };

  PhShadowAtlas();
  ~PhShadowAtlas();

  PhShadowAtlas(const PhShadowAtlas &) = delete;
  PhShadowAtlas &operator=(const PhShadowAtlas &) = delete;

  // Size the atlas for `blocks` and say where each goes: to the same place as
  // long as the same are asked for. Never shrinks within a session, since a
  // scene that needed the room once usually needs it again. Returns false when
  // the atlas cannot be created at all.
  bool place(std::span<const Block> blocks, std::vector<Place> &out);

  PhGpuTexture *depthTexture() const;
  // A throwaway colour target. The depth pass reuses the pipeline the mesh
  // renderer draws depth with, and that one declares a colour attachment;
  // nothing ever reads this.
  PhGpuTexture *colorTexture() const;
  PhGpuSampler *sampler() const;
  // A second depth texture of the same size, for what is kept of the maps; made
  // when it is first asked for, null where it cannot be. It goes when the atlas
  // grows.
  PhGpuTexture *keptTexture();
  // Pixels along one edge. Another means another texture, with nothing in it.
  int size() const;
  bool isValid() const;

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
