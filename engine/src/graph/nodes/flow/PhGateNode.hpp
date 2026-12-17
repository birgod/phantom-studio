#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

class PH_API PhGateNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGateNode();
  ~PhGateNode() override;

  uint64_t pulseCount() const;
  uint64_t blockedCount() const;

  void process() override;

protected:
  void onStart() override;
};
