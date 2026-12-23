#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// How a light comes on and goes out again: up in `attack`, down to `sustain` in
// `decay`, held there while the gate is open, and away in `release`. It gives
// the shape, 0 to 1, which Map or Lerp makes into anything else.
//
// The gate is open for as long as what comes in there is above 0, or `held` is
// on. A pulse at `trigger` is a flash with no length: up, and away. Channels at
// the gate, the keys of a keyboard, are an envelope each.
//
// It is the Signal Envelope for the graph's numbers, with the same shape. It
// moves the same whatever the frame rate; what comes in counts from the frame
// it comes in.
class PH_API PhEnvelopeNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhEnvelopeNode();
  ~PhEnvelopeNode() override;

  double attack() const;
  void setAttack(double seconds);
  double decay() const;
  void setDecay(double seconds);
  double sustain() const;
  void setSustain(double level);
  double release() const;
  void setRelease(double seconds);
  bool held() const;
  void setHeld(bool held);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
