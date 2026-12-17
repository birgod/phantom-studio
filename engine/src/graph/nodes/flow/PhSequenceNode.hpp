#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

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
