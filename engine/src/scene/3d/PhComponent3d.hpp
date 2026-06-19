#pragma once

#include "PhApi.hpp"
#include "PhMatrix.hpp"
#include "PhSceneObject.hpp"
#include "PhTransform.hpp"
#include "PhVector.hpp"
#include <memory>

class PhNode3d;
class PhGpuCommandBuffer;
class PhGpuPrimitiveBatch;

// Context for PhComponent3d::renderGizmo. Editor-only visualizations append
// primitives to `batch`; the scene flushes it once after the whole tree is
// traversed, so every gizmo shares a single draw.
struct PhEditorDrawContext {
  PhGpuPrimitiveBatch &batch;
  PhMatrix4f viewProjection;
  PhVector3f cameraPosition; // for distance-based gizmo scaling
  float viewportWidth = 0.0f;
  float viewportHeight = 0.0f;
  bool selected = false; // is this component's node currently selected
};

// Context for PhComponent3d::pick. Carries both a world-space ray (for solid
// geometry) and the screen projection (for thin screen-space gizmos that pick
// within a fixed pixel radius).
struct PhPickContext {
  PhVector2f cursor;       // screen-space cursor, pixels (origin top-left)
  PhVector3f rayOrigin;    // world-space ray origin
  PhVector3f rayDirection; // world-space ray direction, normalized
  PhMatrix4f viewProjection;
  float viewportWidth = 0.0f;
  float viewportHeight = 0.0f;
};

class PH_API PhComponent3d : public PhSceneObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhComponent3d();
  ~PhComponent3d() override;

  PhComponent3d(const PhComponent3d &) = delete;
  PhComponent3d &operator=(const PhComponent3d &) = delete;
  PhComponent3d(PhComponent3d &&) = delete;
  PhComponent3d &operator=(PhComponent3d &&) = delete;

  PhNode3d *getNode() const;
  void setNode(PhNode3d *node);

  void setFlag(PhComponentFlag flag, bool enabled = true);
  bool hasFlag(PhComponentFlag flag) const;

  PhTransformf &transform();
  const PhTransformf &transform() const;

  // Drawable components (mesh, grid, text, ...) override this. The scene drives
  // every component through this interface, so it needs no per-type knowledge.
  virtual void render3d(PhGpuCommandBuffer &commandBuffer,
                        const PhMatrix4f &viewProjection,
                        const PhVector3f &cameraPosition) {}

  // Editor-only visualization (gizmos, camera frustums, light shapes). Called
  // only in the editor render mode, after geometry, so components can append to
  // the shared primitive batch in `context`. Default: nothing. Plugin
  // components override this to draw their own gizmos with no engine changes.
  virtual void renderGizmo(const PhEditorDrawContext &context) {}

  // Editor viewport pick. Return the nearest positive world-space ray
  // parameter (t along context.rayDirection from context.rayOrigin) at which
  // this component is hit, or a negative value for a miss. Default: miss.
  // Plugin components override this to become selectable.
  virtual float pick(const PhPickContext &context) const { return -1.0f; }
};
