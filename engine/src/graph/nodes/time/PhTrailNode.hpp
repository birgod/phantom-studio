#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Where its value has been over the last `seconds`: `samples` numbers as far
// apart in time, the oldest first and the last what it is now, for a drawing, a
// model that knows a gesture, or Analyze Channels, which makes the highest and
// the average of the last while of it.
//
// It is a tensor, of as many numbers for a number, and samples by numbers for a
// vector, a colour or channels. They are read off between the frames, so there
// are as many whatever the frame rate. Before there was a value it was the
// first.
class PH_API PhTrailNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTrailNode();
  ~PhTrailNode() override;

  double seconds() const;
  void setSeconds(double seconds);
  int samples() const;
  void setSamples(int samples);

  void process() override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
