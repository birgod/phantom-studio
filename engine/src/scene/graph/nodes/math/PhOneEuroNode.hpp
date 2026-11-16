#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Takes the jitter out of a value from a sensor without lagging when it moves:
// much smoothing when it is still, little when it is quick. A number, or each
// channel of a vector.
class PH_API PhOneEuroNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOneEuroNode();
  ~PhOneEuroNode() override;

  float getMinCutoff() const;
  void setMinCutoff(float hertz);
  float getBeta() const;
  void setBeta(float beta);

  void onStart() override;
  void process() override;
};
