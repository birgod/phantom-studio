#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhSceneProgram.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhCameraSourceLayerComponent.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

#include <memory>
#include <string>

/**
 * @brief A layer that shows what its scene is given
 *
 * An opening in the scene, known by the layer's name: which picture it has is
 * not said here but by the Scene Flow the scene plays in, with a wire
 * (PhFlowSceneNode). The same scene can so be used in several states, each with
 * another picture in it, and is not tied to the scene that makes it.
 *
 * A canvas and a camera are taken alike. A camera is drawn for the layer, as a
 * PhCameraSourceLayerComponent has it; a canvas comes in its own size, and is
 * cut or letterboxed to the layer.
 *
 * Another picture takes the place of the last as soon as there is one of it, so
 * the layer is never empty in between. Not wired it shows nothing, and so it
 * does wired to its own scene, which cannot be drawn with itself.
 */
class PH_API PhSceneInputLayerComponent : public PhLayerComponent,
                                          public PhTextureProvider2d {
public:
  using FitMode = PhCameraSourceLayerComponent::FitMode;
  using ResolutionMode = PhCameraSourceLayerComponent::ResolutionMode;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSceneInputLayerComponent();
  ~PhSceneInputLayerComponent() override;

  PhSceneInputLayerComponent(const PhSceneInputLayerComponent &) = delete;
  PhSceneInputLayerComponent &
  operator=(const PhSceneInputLayerComponent &) = delete;

  void setFitMode(FitMode mode);
  FitMode fitMode() const;
  // Of a camera's picture.
  void setResolutionMode(ResolutionMode mode);
  ResolutionMode resolutionMode() const;
  // Whether a 3D camera's picture has the background of its scene, rather than
  // the layers beneath showing through.
  void setShowBackground(bool show);
  bool showBackground() const;

  // What it is wired to, for a person to read; empty while it is not.
  std::string wiredTo() const;
  // What is shown, which may be the last one still, and in its own pixels.
  PhScenePicture shownPicture() const;
  PhVector2f shownSize() const;

  PhTextureResource *providedTexture() const override;
  PhRectf contentRect() const override;
  PhRectf sourceRect() const override;
  // None: the layer keeps its size, whatever it is given.
  PhRectf wholeRect() const override { return {0.0f, 0.0f, 0.0f, 0.0f}; }

  PhVector2f preferredLayerSize() const override;
  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void onUnload() override;
};