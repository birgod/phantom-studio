#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

class PH_API PhDoNNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDoNNode();
  ~PhDoNNode() override;

  uint64_t pulseCount() const;
  uint64_t blockedCount() const;
  uint64_t resetCount() const;

  void process() override;

protected:
  void onStart() override;
};
