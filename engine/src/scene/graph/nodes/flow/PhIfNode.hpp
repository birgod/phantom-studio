#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

class PH_API PhIfNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhIfNode();
  ~PhIfNode() override;

  uint64_t trueCount() const;
  uint64_t falseCount() const;

  void process() override;

protected:
  void onStart() override;
};
