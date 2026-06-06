#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhVariant.hpp"
#include <memory>
#include <string>

// Sink node: captures and logs the value arriving on its single input.
class PH_API PhLogNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLogNode();
  ~PhLogNode() override;

  const PhVariant &lastValue() const;
  std::string lastValueString() const;

  void process() override;
};
