#pragma once

#include "core/PhColor.hpp"
#include "core/PhImage.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <optional>
#include <span>

class PhLayer;
class PhSceneComposite;
class PhGpuTexture;

class PH_API PhSceneCompositeRenderer {
public:
  PhSceneCompositeRenderer();
  ~PhSceneCompositeRenderer();

  PhSceneCompositeRenderer(const PhSceneCompositeRenderer &) = delete;
  PhSceneCompositeRenderer &
  operator=(const PhSceneCompositeRenderer &) = delete;

  // Render target is viewport-resolution (not canvas-resolution): on an
  // enlarged screen, `pixelRatio` of its pixels to one of the viewport's,
  // which the scene's view and the sizes of the overlays are in.
  void setSize(int width, int height, float pixelRatio = 1.0f);
  int width() const;
  int height() const;
  bool isReady() const;

  void setClearColor(const PhColor &color);
  void setPipelinedReadback(bool on);
  // Finish a pipelined read-back the last render left in flight, without
  // rendering again (see PhScene3dRenderer::collectReadback).
  bool collectReadback();
  bool readbackSkipped() const;
  bool hasPendingReadback() const;
  // Hand the picture over on the GPU instead of reading it back (see
  // PhScene3dRenderer::setSharedTarget).
  void setSharedTarget(PhGpuTexture *target);
  // The world -> NDC mapping to draw with. Unset (default) uses the scene's
  // own view, the one the editor pans and zooms; a render that looks somewhere
  // else must not move that view under the person using it.
  void setView(std::optional<PhMatrix4f> worldToNdc);
  // Hover outline, selection outlines and tool overlays (on by default).
  void setEditorOverlays(bool on);
  // `selected` is outlined as the editor's selection (the active one's gizmo
  // draws over its outline).
  bool render(PhSceneComposite &scene, std::span<PhLayer *const> selected = {});
  const PhImage *image() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
