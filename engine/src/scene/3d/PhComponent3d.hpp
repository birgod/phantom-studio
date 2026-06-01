#pragma once

#include "PhApi.hpp"
#include "PhSceneObject.hpp"
#include "PhTransform.hpp"
#include <memory>

class PhNode3d;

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

  PhTransformf &transform();
  const PhTransformf &transform() const;
};
