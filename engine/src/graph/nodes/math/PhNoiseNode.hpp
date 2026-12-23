#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// A number that wanders between `min` and `max`: a flame, a hand that holds a
// camera. It has another place to be `frequency` times a second, and goes there
// smoothly, or jumps when `smooth` is off. More `octaves` add finer and smaller
// movement on top.
//
// It is worked out, not drawn: every time the scene plays it goes the same way,
// whatever the frame rate, and another `seed` is another way. With a `count` it
// is as many at once, channels ch1, ch2 ..., none like another.
//
// What comes in at `offset` is added to where it is, in places: with a
// frequency of 0 it is noise over that instead of over time.
class PH_API PhNoiseNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNoiseNode();
  ~PhNoiseNode() override;

  double frequency() const;
  void setFrequency(double hertz);
  bool smooth() const;
  void setSmooth(bool smooth);
  int octaves() const;
  void setOctaves(int octaves);
  double minValue() const;
  void setMinValue(double value);
  double maxValue() const;
  void setMaxValue(double value);
  int seed() const;
  void setSeed(int seed);
  int count() const;
  void setCount(int count);

  void process() override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
