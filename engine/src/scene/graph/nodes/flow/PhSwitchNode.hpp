#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

class PH_API PhSwitchNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSwitchNode();
  ~PhSwitchNode() override;

  uint64_t pulseCount() const;
  int lastIndex() const;

  void process() override;

protected:
  void onStart() override;
};
