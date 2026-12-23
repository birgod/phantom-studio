#pragma once

#include "graph/PhGraphNode.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Transform node: out = a + (b - a) * t; of channels and the like, for each of
// them. What b or t has none for stays as it is in a.
class PH_API PhLerpNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLerpNode();
  ~PhLerpNode() override;

  PhChannelMatch match() const;
  void setMatch(PhChannelMatch match);

  void process() override;
};
