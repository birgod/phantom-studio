#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Started, it waits for its condition to hold and goes on: the arm is there,
// the door is open.
class PH_API PhWaitUntilNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWaitUntilNode();
  ~PhWaitUntilNode() override;

  double timeout() const;
  void setTimeout(double seconds);
  bool waiting() const;

  void process() override;
  bool needsGraphTick() const override;
  std::string failureMessage() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
