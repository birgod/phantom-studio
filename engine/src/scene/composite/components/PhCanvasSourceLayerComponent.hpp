#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

#include <memory>
#include <string>

class PhLayer;
class PhTextureResource;

/**
 * @brief A layer that shows another canvas of this scene
 *
 * Only a canvas. A texture asset -- an image, a movie, a camera, a 3D camera's
 * render texture -- is what a sprite (PhSpriteLayerComponent) shows, so a
 * second way to show one here would only be two answers to one question.
 *
 * What a mapping canvas is built from: a canvas the size of a projector, a
 * layer of this showing the content canvas, and the ordinary 2D components
 * beside it -- crop, warp, edge blend -- placing it on the wall. Both ends are
 * in one scene, so the whole of the routing is visible in one viewport.
 *
 * **The canvas is referred to by its node id**, shown by name. A name is not an
 * identity: two canvases can share one -- a new canvas is called "Canvas" until
 * someone renames it -- and the first of them would win, which could be the
 * very canvas this layer is drawn into. A rename would also cut the routing.
 *
 * The reference points one way. The canvas shown is not told and holds nothing
 * pointing back, so deleting the layer leaves the content exactly as it was.
 *
 * **A canvas never shows itself**, directly or through canvases it shows: a
 * canvas cannot sample the texture it is rendering into, and a longer loop has
 * no order to render in. Such a source shows nothing and is not offered.
 */
class PH_API PhCanvasSourceLayerComponent : public PhLayerComponent,
                                            public PhTextureProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCanvasSourceLayerComponent();
  ~PhCanvasSourceLayerComponent() override;

  PhCanvasSourceLayerComponent(const PhCanvasSourceLayerComponent &) = delete;
  PhCanvasSourceLayerComponent &
  operator=(const PhCanvasSourceLayerComponent &) = delete;

  // The node id of the canvas in this scene whose picture to show. A scene
  // saved before canvases were referred to by id holds a name here instead;
  // it still resolves (see sourceCanvasLayer) and is replaced by the id of the
  // canvas it resolved to, so the next save stores that.
  void setSourceCanvas(const std::string &canvasId);
  const std::string &sourceCanvas() const;

  // The canvas this layer shows, or null. Not checked for loops: what
  // renders it, and what is offered, decide that.
  PhLayer *sourceCanvasLayer() const;

  // The canvases this layer can show, for the property dropdown: every canvas
  // except the one it is drawn into and those that already show that one. Each
  // is "id\tname", the name followed by its size where two share it.
  std::string sourceCanvasOptions() const;

  PhTextureResource *providedTexture() const override;

  bool hasLiveContent() const override { return true; }
  void onUpdateContent() override;
  void onLoad() override;
  void onUnload() override;

private:
  // Replace a legacy name with the id of the canvas it resolves to.
  void adoptCanvasId();
};
