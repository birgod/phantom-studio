#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhEvent.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <memory>

class PhGpuCommandBuffer;

enum class GizmoHandle2d {
  None,
  Body,
  TL, TC, TR,
  ML, MR,
  BL, BC, BR,
  RotateHandle,
};

class PH_API PhGizmoComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGizmoComponent2d();
  ~PhGizmoComponent2d() override;

  PhGizmoComponent2d(const PhGizmoComponent2d &) = delete;
  PhGizmoComponent2d &operator=(const PhGizmoComponent2d &) = delete;

  bool isDragging() const;
  GizmoHandle2d getHighlightHandle() const;

  void render(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho);
  bool onEvent(const PhEvent &event) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  bool ensurePipeline();
  void invalidateGpu();

  struct HandlePositions {
    PhVector2f tl, tc, tr, ml, mr, bl, bc, br, rot;
    bool valid = false;
  };

  HandlePositions computeHandlesCanvas() const;
  HandlePositions computeHandlesViewport() const;

  bool hitHandle(const PhVector2f &vpMouse, const PhVector2f &handleVp) const;
  GizmoHandle2d hitTestGizmo(const PhVector2f &vpMouse) const;

  PhVector2f viewportToCanvas(float vpX, float vpY) const;
  PhVector2f canvasToViewport(float cx, float cy) const;
  PhVector2f rotateLocal(float lx, float ly, float deg) const;

  bool onMouseButton(const PhMouseButtonEvent &e);
  bool onMouseMove(const PhMouseMoveEvent &e);
  void applyResize(float canvasMouseX, float canvasMouseY);
};
