#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

class PH_API PhOnceNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOnceNode();
  ~PhOnceNode() override;

  bool armed() const;
  uint64_t pulseCount() const;
  uint64_t blockedCount() const;
  uint64_t resetCount() const;

  void process() override;

protected:
  void onStart() override;
};
