#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <memory>

class PhGpuCommandBuffer;

class PH_API PhGridRendererComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGridRendererComponent3d();
  ~PhGridRendererComponent3d() override;

  PhGridRendererComponent3d(const PhGridRendererComponent3d &) = delete;
  PhGridRendererComponent3d &
  operator=(const PhGridRendererComponent3d &) = delete;

  void setNearFade(float dist);
  float getNearFade() const;
  void setFarFade(float dist);
  float getFarFade() const;

  void render3d(PhGpuCommandBuffer &cb, const PhMatrix4f &viewProjection,
                const PhVector3f &cameraPosition) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  bool ensurePipeline();
};
