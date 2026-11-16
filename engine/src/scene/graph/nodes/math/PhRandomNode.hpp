#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

class PH_API PhRandomNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRandomNode();
  ~PhRandomNode() override;

  uint64_t pulseCount() const;
  double lastValue() const;

  void process() override;

protected:
  void onStart() override;
};
