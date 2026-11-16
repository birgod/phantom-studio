#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

class PH_API PhFlipFlopNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFlipFlopNode();
  ~PhFlipFlopNode() override;

  bool nextIsA() const;
  uint64_t aCount() const;
  uint64_t bCount() const;
  uint64_t resetCount() const;

  void process() override;

protected:
  void onStart() override;
};
