#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

class PH_API PhSequenceNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSequenceNode();
  ~PhSequenceNode() override;

  uint64_t pulseCount() const;

  void process() override;

protected:
  void onStart() override;
};
