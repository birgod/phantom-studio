#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhEnvironmentMap.hpp"

#include <memory>
#include <vector>

class PhGpuTexture;

// All that is round a person, as each of their eyes sees it when the head turns
// to it: an eye is then beside the middle, square to where it looks, wherever
// that is.
//
// No picture has that from one place, so each eye's is put together from views
// from several places on the circle it goes round on. Between them the picture
// is moved to where it belongs, by how far away what is in it is.
//
// Straight up and down there is no way the head is turned, so the eyes come
// together towards there.
class PH_API PhStereoPanorama {
public:
  static constexpr int FewestViews = 4;
  static constexpr int MostViews = 32;

  struct Setting {
    PhVector3f position{0.0f, 0.0f, 0.0f}; // between the eyes
    float eyeDistance = 0.064f;
    // How far away things are in the same place for both. 0: endlessly far.
    float convergenceDistance = 0.0f;
    // Round the horizon, in fours. Those further up and down follow from it.
    int views = 8;
    int faceSize = 1024; // pixels over a quarter turn
    float nearPlane = 0.1f;
    float farPlane = 1000.0f;
  };

  // One of the views an eye's picture is put together from.
  struct View {
    PhVector3f position;
    PhVector3f forward;
    PhMatrix4f viewProjection;
    PhGpuScissor tile;
  };

  PhStereoPanorama();
  ~PhStereoPanorama();

  PhStereoPanorama(const PhStereoPanorama &) = delete;
  PhStereoPanorama &operator=(const PhStereoPanorama &) = delete;

  // Once a frame.
  bool prepare(const Setting &setting, const PhColor &clearColor);

  // What to draw into texture() and depth(), each in its tile, and then
  // composite() before the other eye's go into the same place.
  std::vector<View> views(bool right) const;
  PhGpuTexture *texture() const;
  PhGpuTexture *depth() const;

  // Every pixel of `target`, which has the format a scene is drawn in.
  // `background` is where the layout has no direction. Outside any pass.
  bool composite(PhGpuCommandBuffer &commands, PhGpuTexture &target,
                 PhEnvironmentLayout layout, const PhColor &background,
                 bool right) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
