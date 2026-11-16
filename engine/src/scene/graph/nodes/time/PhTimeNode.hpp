#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Source node: outputs elapsed seconds since the scene started, accumulating
// each update step (advances on Play and on a paused Step).
class PH_API PhTimeNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTimeNode();
  ~PhTimeNode() override;

  double time() const;

  void process() override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
