#pragma once

#include "PhApi.hpp"
#include "PhMatrix.hpp"
#include "PhSceneObject.hpp"
#include "PhTransform.hpp"
#include "PhVector.hpp"
#include <memory>

class PhNode3d;
class PhGpuCommandBuffer;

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
};
