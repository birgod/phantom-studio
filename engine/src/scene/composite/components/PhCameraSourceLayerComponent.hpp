#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

#include <memory>
#include <string>

class PhCameraFeed;

/**
 * @brief A layer that shows a camera of another scene: 3D or 2D
 *
 * The camera's scene is another scene, on another runtime, so the layer does
 * not draw it: it asks that scene for a feed (PhCameraFeed) of the camera and
 * shows what comes back.
 *
 * The camera has a resolution of its own and the layer never changes it: one
 * camera can be shown in many places. What the layer decides is how that
 * frame meets its own shape (FitMode) and how many pixels the picture is drawn
 * with (ResolutionMode). Whatever it decides, the picture is only ever the
 * camera's frame or the middle of it -- never more than the camera sees.
 *
 * What a render texture asset does, without the asset: nothing to create,
 * nothing to size, nothing to wire on two sides. The asset still has its own
 * uses -- a 3D material sampling the camera, one picture shown in many
 * places -- and a sprite shows it.
 *
 * The camera is the whole reference. Its id is unique across scenes, so the
 * scene it is in is found from it rather than chosen first -- one choice, from
 * every camera of every open scene.
 *
 * Nothing is shown while the camera's scene is not loaded: it is only ever
 * drawn by its own runtime, and an unloaded scene has none.
 */
class PH_API PhCameraSourceLayerComponent : public PhLayerComponent,
                                            public PhTextureProvider2d {
public:
  // How the camera's frame meets a layer of another shape.
  //
  // `Fill` covers the layer with the middle of the frame, cutting off what
  // overhangs. `Fit` shows the whole frame and leaves the rest of the layer
  // empty. `Stretch` shows the whole frame over the whole layer, out of
  // proportion. Of one shape, all three are the same picture.
  enum class FitMode { Fill, Fit, Stretch };

  // How many pixels the picture is drawn with.
  //
  // `Camera` is the camera's own resolution, wherever and however large the
  // layer is shown: what it would really record. `Layer` is the pixels the
  // layer covers on its canvas, so a small layer costs little and a large one
  // stays sharp.
  enum class ResolutionMode { Camera, Layer };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCameraSourceLayerComponent();
  ~PhCameraSourceLayerComponent() override;

  PhCameraSourceLayerComponent(const PhCameraSourceLayerComponent &) = delete;
  PhCameraSourceLayerComponent &
  operator=(const PhCameraSourceLayerComponent &) = delete;

  // The camera to show, by id (PhCameraComponent3d, PhProjectorComponent3d,
  // PhCameraComponent2d), or the node it is on.
  void setSourceCamera(const std::string &cameraId);
  const std::string &sourceCamera() const;

  // Dropdown choices, "id\tscene / camera" per line: every camera of every
  // open scene.
  std::string sourceCameraOptions() const;

  void setFitMode(FitMode mode);
  FitMode fitMode() const;

  void setResolutionMode(ResolutionMode mode);
  ResolutionMode resolutionMode() const;

  // Whether what is behind everything in the camera's scene is part of the
  // picture, rather than left clear for the layers beneath.
  void setShowBackground(bool show);
  bool showBackground() const;

  // The size the picture is asked for at, per the two modes: of the frame's
  // shape, or of the layer's for Fill.
  int pictureWidth() const;
  int pictureHeight() const;

  PhTextureResource *providedTexture() const override;
  // Fit's letterbox: the frame's shape, centred in the layer.
  PhRectf contentRect() const override;

  // The picture changes on the camera scene's clock, not this one's.
  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void onUnload() override;
};
