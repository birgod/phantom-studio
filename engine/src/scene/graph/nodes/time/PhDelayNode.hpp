#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

class PH_API PhDelayNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDelayNode();
  ~PhDelayNode() override;

  double delaySeconds() const;
  void setDelaySeconds(double seconds);

  uint64_t pulseCount() const;

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
