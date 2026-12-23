#pragma once

#include "graph/PhGraphNode.hpp"
#include "graph/nodes/signal/PhSignalOscillatorNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// A slow wave, for a light that breathes or a head that sways: the oscillator
// of the graph's numbers. It goes from `min` to `max` and back `frequency`
// times a second; a sine and a triangle begin in the middle and go up.
//
// With a `count` it is as many waves at once, channels ch1, ch2 ..., each a
// little behind the one before it: `spread` is how many turns there are from
// the first round to the first again, so 1 is one wave running through a row of
// lamps.
//
// What comes in at `phase` is added, in turns. The musical clock's position
// there, with a frequency of 0, is a wave a beat, which stops as the music
// does. Many channels there are a wave each.
//
// The wave is the same whatever the frame rate, and goes on from where it is
// when the frequency changes.
class PH_API PhLfoNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLfoNode();
  ~PhLfoNode() override;

  PhSignalWaveform waveform() const;
  void setWaveform(PhSignalWaveform waveform);
  double frequency() const;
  void setFrequency(double hertz);
  double minValue() const;
  void setMinValue(double value);
  double maxValue() const;
  void setMaxValue(double value);
  double startPhase() const;
  void setStartPhase(double turns);
  double pulseWidth() const;
  void setPulseWidth(double width);
  int count() const;
  void setCount(int count);
  double spread() const;
  void setSpread(double turns);

  void process() override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
