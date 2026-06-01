#pragma once

#include "PhApi.hpp"
#include "PhSceneObject.hpp"
#include <memory>

class PhNode2d;

class PH_API PhComponent2d : public PhSceneObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhComponent2d();
  ~PhComponent2d() override;

  PhComponent2d(const PhComponent2d &) = delete;
  PhComponent2d &operator=(const PhComponent2d &) = delete;
  PhComponent2d(PhComponent2d &&) = delete;
  PhComponent2d &operator=(PhComponent2d &&) = delete;

  PhNode2d *getNode() const;
  void setNode(PhNode2d *node);
};
