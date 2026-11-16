#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

class PH_API PhNextTickNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNextTickNode();
  ~PhNextTickNode() override;

  uint64_t pulseCount() const;

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
};
