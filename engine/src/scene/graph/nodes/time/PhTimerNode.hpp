#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

class PH_API PhTimerNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTimerNode();
  ~PhTimerNode() override;

  double intervalSeconds() const;
  void setIntervalSeconds(double seconds);

  bool repeat() const;
  void setRepeat(bool repeat);

  uint64_t tickCount() const;

  void process() override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
