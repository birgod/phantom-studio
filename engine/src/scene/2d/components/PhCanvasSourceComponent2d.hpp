#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhRef.hpp"
#include "PhTextureProvider2d.hpp"
#include <memory>
#include <string>

class PhTextureResource;

/**
 * @brief A layer that shows another canvas of this scene, or a texture
 *
 * What a mapping canvas is built from: a canvas the size of a projector, a
 * layer of this showing the content canvas, and the ordinary 2D components
 * beside it -- crop, warp, edge blend -- placing it on the wall. Both ends are
 * in one scene, so the reference is a canvas name and the whole of the routing
 * is visible in one viewport.
 *
 * The reference points one way. The canvas shown is not told and holds nothing
 * pointing back, so deleting the layer leaves the content exactly as it was.
 *
 * **A canvas never shows itself**, directly or through canvases it shows: a
 * canvas cannot sample the texture it is rendering into, and a longer loop has
 * no order to render in. Such a source shows nothing and is not offered.
 */
class PH_API PhCanvasSourceComponent2d : public PhComponent2d,
                                         public PhTextureProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCanvasSourceComponent2d();
  ~PhCanvasSourceComponent2d() override;

  PhCanvasSourceComponent2d(const PhCanvasSourceComponent2d &) = delete;
  PhCanvasSourceComponent2d &
  operator=(const PhCanvasSourceComponent2d &) = delete;

  // The name of the canvas in this scene whose picture to show.
  void setSourceCanvas(const std::string &name);
  const std::string &getSourceCanvas() const;

  // Or a texture asset: a 3D camera's render target, a movie, a camera, a
  // stream. Used when no canvas is named -- a named canvas wins, so there is
  // one answer rather than two competing ones.
  void setSourceTexture(PhSharedRef<PhTextureResource> texture);
  PhSharedRef<PhTextureResource> getSourceTexture() const;

  // The canvases this layer can show, for the property dropdown: every canvas
  // except the one it is drawn into and those that already show that one.
  std::string getSourceCanvasOptions() const;

  PhTextureResource *texture() const override;

  bool hasLiveContent() const override { return true; }
  void onUpdateContent() override;
  void onUnload() override;
};
