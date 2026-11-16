#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

#include <memory>
#include <string>

class PhCameraSourceLayerComponent;

// The live frame a 3D camera's picture was drawn for, behind that picture: the
// layer broadcast AR puts under its CG.
//
// It shows no source of its own. The 3D scene takes a step for each frame of
// its plate (PhScene3d::getPlate) and the picture it draws carries that frame
// (PhFrameStamp::plate), so this asks a Camera Source layer of the same canvas
// what it is showing and shows the frame that came with it. So the two cannot
// part: a CG picture that runs late brings its frame late with it, and however
// the scenes' steps fall, what goes out is the frame the tracker was read for.
//
// ⚠️ Read as the canvas is recorded, not in the content pass: the other scene
// can publish a new picture in between, and that picture would be drawn over
// the frame of the one before it. Both are read under the same hold of the GPU
// lock.
class PH_API PhPlateSourceLayerComponent : public PhLayerComponent,
                                           public PhTextureProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPlateSourceLayerComponent();
  ~PhPlateSourceLayerComponent() override;

  PhPlateSourceLayerComponent(const PhPlateSourceLayerComponent &) = delete;
  PhPlateSourceLayerComponent &
  operator=(const PhPlateSourceLayerComponent &) = delete;

  // The Camera Source layer whose frames to show: the layer's node or its
  // component. Empty: the first in this canvas.
  const std::string &getCameraLayer() const;
  void setCameraLayer(const std::string &id);
  std::string getCameraLayerOptions() const;

  // The sequence number of the frame showing, and how many of the plate's
  // frames were never shown, because no picture was drawn for them.
  uint64_t getShownSequence() const;
  uint64_t getSkippedFrames() const;
  PhDiagnostic getStatus() const;

  PhTextureResource *texture() const override;
  void renderOffscreen2d(PhGpuCommandBuffer &cb) override;
};
