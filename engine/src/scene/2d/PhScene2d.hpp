#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhMatrix.hpp"
#include "PhScene.hpp"
#include <memory>
#include <vector>

class PhNode2d;
class PhGpuCommandBuffer;

class PH_API PhScene2d : public PhScene {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScene2d();
  ~PhScene2d() override;

  PhScene2d(const PhScene2d &) = delete;
  PhScene2d &operator=(const PhScene2d &) = delete;
  PhScene2d(PhScene2d &&) = delete;
  PhScene2d &operator=(PhScene2d &&) = delete;

  void setCanvasSize(int width, int height);
  int getCanvasWidth() const;
  int getCanvasHeight() const;

  void setClearColor(const PhColor &color);
  PhColor getClearColor() const;

  PhNode2d *getRootNode();
  const PhNode2d *getRootNode() const;

  void updateTextures();
  void renderScene(PhGpuCommandBuffer &commandBuffer);

  void removeNodeSafe(PhNode2d *node);
  void flushPendingDeletions();

protected:
  void onSceneLoad() override;
  void onSceneUnload() override;
  void onSceneStart() override;
  void onSceneStop() override;
  void onSceneUpdate(double deltaTime) override;
  void onSceneEvent(const PhEvent &event) override;
  void onSceneRender(PhGpuCommandBuffer &commandBuffer) override;

private:
  void collectNodes(PhNode2d *node, std::vector<PhNode2d *> &out) const;
};
