#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Gives its value as it was `delay` seconds ago, of any type: a second lamp
// that follows the first, a cursor with a trail. Delay does it for a pulse.
//
// The first value there is comes at once, so there is one from the start. Every
// value on its way is kept: of pictures, a long delay is a lot of memory. One
// that is drawn anew in place, as a texture is, is shown as it is now.
class PH_API PhValueDelayNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhValueDelayNode();
  ~PhValueDelayNode() override;

  double delay() const;
  void setDelay(double seconds);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
