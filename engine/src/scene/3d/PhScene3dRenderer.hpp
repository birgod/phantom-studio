#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhImage.hpp"
#include "PhShadingMode.hpp"
#include <memory>
#include <vector>

class PhScene3d;
class PhCameraComponent3d;
class PhNode3d;
class PhPostProcessChain;

class PH_API PhScene3dRenderer {
public:
  PhScene3dRenderer();
  ~PhScene3dRenderer();

  PhScene3dRenderer(const PhScene3dRenderer &) = delete;
  PhScene3dRenderer &operator=(const PhScene3dRenderer &) = delete;

  // (Re)create the render target for the given size
  void setSize(int width, int height);

  int width() const;
  int height() const;
  bool isReady() const;

  // Clear color used at the start of each render pass
  void setClearColor(const PhColor &color);

  // How this view shades its geometry. A per-viewport choice, like the camera:
  // one viewport can be a wireframe while another shows the same scene fully
  // shaded.
  void setShadingMode(PhShadingMode mode);
  PhShadingMode getShadingMode() const;

  // Exposure / tone mapping / FXAA applied between the HDR scene pass and the
  // overlays. Held here rather than on the scene: two viewports onto one scene
  // can be exposed differently, the way two cameras would be.
  PhPostProcessChain &postProcess();

  // Pipeline the GPU->CPU readback: image() returns the previous render (one
  // frame of latency) but the render thread never stalls on the GPU. For a
  // steady per-frame viewport; leave off for one-shot renders (previews).
  void setPipelinedReadback(bool on);

  // Render scene and download pixels to CPU image
  // Returns true on success
  bool render(PhScene3d &scene);
  bool renderEditor(PhScene3d &scene, PhCameraComponent3d &camera,
                    const std::vector<PhNode3d *> &selectedNodes);

  // RGBA8 image data after a successful render()
  const PhImage *image() const;

private:
  bool renderImpl(PhScene3d &scene, PhCameraComponent3d *camera,
                  const std::vector<PhNode3d *> *selectedNodes);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
