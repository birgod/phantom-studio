#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

class PH_API PhManualTriggerNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhManualTriggerNode();
  ~PhManualTriggerNode() override;

  uint64_t pulseCount() const;

  void process() override;
  bool startsRun() const override { return true; }
  void startRun(const PhVariant &event) override;

protected:
  void onStart() override;
};
