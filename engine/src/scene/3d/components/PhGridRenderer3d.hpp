#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <memory>

class PhGpuCommandBuffer;

class PH_API PhGridRenderer3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGridRenderer3d();
  ~PhGridRenderer3d() override;

  PhGridRenderer3d(const PhGridRenderer3d &) = delete;
  PhGridRenderer3d &operator=(const PhGridRenderer3d &) = delete;

  void  setNearFade(float dist);
  float getNearFade() const;
  void  setFarFade(float dist);
  float getFarFade() const;

  void render(PhGpuCommandBuffer &cb, const PhMatrix4f &viewProjection,
              const PhVector3f &cameraPosition);

protected:
  void onStart() override;
  void onStop() override;

private:
  bool ensurePipeline();
};
