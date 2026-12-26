#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>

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

  // RGBA32F: metres along the view, 0 for nothing; how many pixels to the right
  // and up it was before; 1 where there is something.
  PhGpuTexture *distances() const { return _distances.get(); }
  // RGBA16F: which way it faces in the world, and 1 where that is known.
  PhGpuTexture *normals() const { return _normals.get(); }
  // How long the movement took; 0 where nothing is known of one, which then is
  // none.
  double seconds() const { return _seconds; }

private:
  std::unique_ptr<PhGpuTexture> _seen;
  std::unique_ptr<PhGpuTexture> _depth;
  std::unique_ptr<PhGpuTexture> _metres;
  std::unique_ptr<PhGpuTexture> _distances;
  std::unique_ptr<PhGpuTexture> _normals;
  double _seconds = 0.0;
};
