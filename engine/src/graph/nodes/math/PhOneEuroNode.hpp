#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Takes the jitter out of a value from a sensor without lagging when it moves:
// much smoothing when it is still, little when it is quick. A number, or each
// of those a vector, a colour, a rotation or channels are made of.
class PH_API PhOneEuroNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOneEuroNode();
  ~PhOneEuroNode() override;

  float minCutoff() const;
  void setMinCutoff(float hertz);
  float beta() const;
  void setBeta(float beta);

  void onStart() override;
  void process() override;
};
