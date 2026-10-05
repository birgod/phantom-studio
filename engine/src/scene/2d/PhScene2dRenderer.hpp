#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhImage.hpp"
#include "PhMatrix.hpp"
#include <memory>
#include <optional>

class PhScene2d;
class PhGpuTexture;

class PH_API PhScene2dRenderer {
public:
  PhScene2dRenderer();
  ~PhScene2dRenderer();

  PhScene2dRenderer(const PhScene2dRenderer &) = delete;
  PhScene2dRenderer &operator=(const PhScene2dRenderer &) = delete;

  // Render target is viewport-resolution (not canvas-resolution).
  void setSize(int width, int height);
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
  // Hover outline and tool overlays (on by default).
  void setEditorOverlays(bool on);
  bool render(PhScene2d &scene);
  const PhImage *image() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
