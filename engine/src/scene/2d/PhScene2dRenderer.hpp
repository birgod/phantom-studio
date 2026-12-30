#pragma once

#include "core/PhColor.hpp"
#include "core/PhImage.hpp"
#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <span>

class PhCameraComponent2d;
class PhGpuTexture;
class PhNode2d;
class PhScene2d;

/**
 * @brief Draws a 2D scene into a picture: a camera's, or the editor's view
 *
 * The same shape as the other scenes' view renderers: a size, a clear colour,
 * a picture that is read back (or drawn into a shared texture instead), so a
 * runtime treats them alike.
 */
class PH_API PhScene2dRenderer {
public:
  PhScene2dRenderer();
  ~PhScene2dRenderer();

  PhScene2dRenderer(const PhScene2dRenderer &) = delete;
  PhScene2dRenderer &operator=(const PhScene2dRenderer &) = delete;

  // In pixels of the picture. The editor's view has fewer of its own where the
  // screen is enlarged: `pixelRatio` of the picture's to one of the view's,
  // which the view's scale and the sizes of its gizmos are in.
  void setSize(int width, int height, float pixelRatio = 1.0f);
  int width() const;
  int height() const;
  bool isReady() const;
  void setClearColor(const PhColor &color);
  // What the editor's view is cleared to (under its grid).
  static PhColor editorBackground();

  void setPipelinedReadback(bool on);
  bool collectReadback();
  bool readbackSkipped() const;
  bool hasPendingReadback() const;
  // Draw into `target` (a texture the view brought) instead of reading back.
  void setSharedTarget(PhGpuTexture *target);

  // What `camera` sees, cleared to its background.
  bool render(PhScene2d &scene, PhCameraComponent2d &camera);
  // The editor's view (PhScene2d::editorViewProjection), with the gizmos and
  // the outline of what is selected.
  bool renderEditor(PhScene2d &scene, std::span<PhNode2d *const> selected = {});
  // The world rectangle `region` (y up) over the whole picture, cleared to the
  // clear colour: a part of the scene seen without a camera, and without
  // touching the editor's view (a capture). The picture's shape should be the
  // region's. With `overlays`, the editor's grid and gizmos as well.
  bool renderRegion(PhScene2d &scene, const PhRectf &region, bool overlays);

  const PhImage *image() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
