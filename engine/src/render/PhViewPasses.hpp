#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuTexture;
struct PhViewMotion;

// What a view holds besides its colours, for whoever puts its picture together
// with others: how far things are, how they moved and which way they face. Of
// the opaque ones only, as sharp as they are without any blur.
class PH_API PhViewPasses {
public:
  PhViewPasses();
  ~PhViewPasses();

  PhViewPasses(const PhViewPasses &) = delete;
  PhViewPasses &operator=(const PhViewPasses &) = delete;

  // Of a view of `width` by `height` from `eye` through `viewProjection`.
  // `drawSeen` as PhScreenReflections::render has it, `moved` is
  // PhMotionPicture's or null, and `seconds` how long before the moment before
  // was. Outside of any pass.
  bool render(PhGpuCommandBuffer &commands, const PhMatrix4f &viewProjection,
              const PhVector3f &eye, int width, int height,
              const PhViewMotion &motion, double seconds, PhGpuTexture *moved,
              const std::function<void()> &drawSeen);

  // After render(), of the same view: which of `things`, by their names, is
  // seen where. `draw` draws the depth of one as phDrawMeshDepth does. What has
  // none is no thing, and hides those behind it. What covers a point in part
  // is there in as many of the pictures, one after the other, as that is of all
  // (shader/mark_share.hlsli); `picture` counts them.
  bool mark(PhGpuCommandBuffer &commands, const PhMatrix4f &viewProjection,
            const PhVector3f &eye, int width, int height,
            const std::vector<std::string> &things,
            const std::function<void(size_t thing, uint32_t picture)> &draw);

  // RGBA32F: metres along the view, 0 for nothing; how many pixels to the right
  // and up it was before; 1 where there is something.
  PhGpuTexture *distances() const { return _distances.get(); }
  // RGBA16F: which way it faces in the world, and 1 where that is known.
  PhGpuTexture *normals() const { return _normals.get(); }
  // How long the movement took; 0 where nothing is known of one, which then is
  // none.
  double seconds() const { return _seconds; }
  // RGBA8: the number of a thing, its low byte and its high one. 0 is none,
  // else it is the one before in names(), which has each name once.
  PhGpuTexture *marks() const { return _marks.get(); }
  const std::vector<std::string> &names() const { return _names; }

private:
  std::unique_ptr<PhGpuTexture> _seen;
  std::unique_ptr<PhGpuTexture> _depth;
  std::unique_ptr<PhGpuTexture> _metres;
  std::unique_ptr<PhGpuTexture> _distances;
  std::unique_ptr<PhGpuTexture> _normals;
  double _seconds = 0.0;
  std::unique_ptr<PhGpuTexture> _bytes[2]; // of the numbers
  std::unique_ptr<PhGpuTexture> _markMetres;
  std::unique_ptr<PhGpuTexture> _marks;
  std::vector<std::string> _names;
  uint32_t _picture = 0;
};
