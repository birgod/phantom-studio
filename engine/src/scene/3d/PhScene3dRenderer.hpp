#pragma once

#include "core/PhColor.hpp"
#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhShadingMode.hpp"

#include <memory>
#include <vector>

class PhScene3d;
class PhCameraComponent3d;
class PhPanoramicCameraComponent3d;
class PhUvCameraComponent3d;
class PhNode3d;
class PhPostProcessChain;
class PhGpuTexture;

class PH_API PhScene3dRenderer {
public:
  PhScene3dRenderer();
  ~PhScene3dRenderer();

  PhScene3dRenderer(const PhScene3dRenderer &) = delete;
  PhScene3dRenderer &operator=(const PhScene3dRenderer &) = delete;

  // In pixels of the picture. The editor's view has fewer of its own where the
  // screen is enlarged: `pixelRatio` of the picture's to one of the view's,
  // which the sizes and widths of the overlays are in.
  void setSize(int width, int height, float pixelRatio = 1.0f);

  int width() const;
  int height() const;
  bool isReady() const;

  // Clear color used at the start of each render pass
  void setClearColor(const PhColor &color);

  // How this view shades its geometry. A per-viewport choice, like the camera:
  // one viewport can be a wireframe while another shows the same scene fully
  // shaded.
  void setShadingMode(PhShadingMode mode);
  PhShadingMode shadingMode() const;

  // Exposure / tone mapping / FXAA applied between the HDR scene pass and the
  // overlays. Held here rather than on the scene: two viewports onto one scene
  // can be exposed differently, the way two cameras would be.
  PhPostProcessChain &postProcess();

  // Each render is one picture by itself, not the next of a view that goes on:
  // bounced light, reflections and temporal anti-aliasing, which build up over
  // several, are there at once, for the time of as many. It has no motion blur
  // then. Not for a panorama, which has none of them.
  void setStandsAlone(bool on);

  // PhMovingDetail::Detail, of a view through a camera. Fewer pixels are
  // stretched over the whole picture, and what is drawn on top of that is as
  // sharp as ever.
  void setDetail(float coarseness, float resolution);

  // Pipeline the GPU->CPU readback: image() returns the previous render (one
  // frame of latency) but the render thread never stalls on the GPU. For a
  // steady per-frame viewport; leave off for one-shot renders (previews).
  void setPipelinedReadback(bool on);
  // Finish a pipelined read-back the last render left in flight, without
  // rendering again: true when it was done and image() now holds it. Never
  // waits. A view that renders only on change calls this on the steps between
  // changes, so its last frame still arrives.
  bool collectReadback();
  // The last render's pipelined read-back was dropped (the one before it was
  // still in flight): render again to have it shown.
  bool readbackSkipped() const;
  // A pipelined read-back is still in flight.
  bool hasPendingReadback() const;

  // Hand the picture over on the GPU instead of reading it back: the next
  // render ends by copying it into `target` (PhGpuTexture::copyFrom), and
  // image() is left as it was. Null, the default, reads back. Not owned; a
  // texture of this renderer's size, in RGBA8.
  void setSharedTarget(PhGpuTexture *target);

  // Render scene and download pixels to CPU image
  // Returns true on success
  bool render(PhScene3d &scene);
  // The same, from a camera the caller names rather than the scene's own. Still
  // a runtime render: no grid, no gizmos, no selection outline -- what this
  // camera would produce, not what an editor makes of it.
  bool render(PhScene3d &scene, PhCameraComponent3d &camera);
  // A panoramic camera has no projection matrix, so it cannot go through the
  // overloads above. It gets its own: six views folded into its layout, then
  // the same grading and readback everything else gets.
  bool render(PhScene3d &scene, PhPanoramicCameraComponent3d &camera);
  // Nor has a UV camera.
  bool render(PhScene3d &scene, PhUvCameraComponent3d &camera);
  bool renderEditor(PhScene3d &scene, PhCameraComponent3d &camera,
                    const std::vector<PhNode3d *> &selectedNodes);

  // RGBA8 image data after a successful render()
  const PhImage *image() const;

  // Also read back the depth, as a depth camera would measure it:
  // depthImage() after each render(scene, camera) -- not a panorama, not the
  // editor's view, not through a lens that bends the picture. Read back at
  // once, whether or not the picture is pipelined.
  void setDepthReadback(bool on);
  // R32F: metres along the camera's view (scene units taken as metres), 0
  // where nothing was drawn. Null when the last render read back no depth.
  const PhImage *depthImage() const;

private:
  bool renderImpl(PhScene3d &scene, PhCameraComponent3d *camera,
                  const std::vector<PhNode3d *> *selectedNodes);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
