#pragma once

#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// What a band of a spectrum is given as.
enum class PhSpectrumScale {
  Loudness,  // as it is heard: 0 at `floor` and below, 1 at full level
  Amplitude, // as high as a sine that is as loud goes
};

// How loud a sound is from its low notes to its high ones, each frame, as
// channels: a lamp for the kick drum, a row of bars. Each is named after the
// middle of its band, so Select Channels has all the bass at "[20-250]Hz".
//
// It takes either kind of sound there is in a graph: the `audio` of a
// microphone or a video, or the `signal` of a patch, which it listens to
// without changing it. With both it is the signal.
//
// It is how it is just now, and flickers as music does: Smooth, with a rise
// time of 0, lets it fall gently.
class PH_API PhAudioSpectrumNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioSpectrumNode();
  ~PhAudioSpectrumNode() override;

  int bands() const;
  void setBands(int bands);
  double lowest() const;
  void setLowest(double hertz);
  double highest() const;
  void setHighest(double hertz);
  double window() const;
  void setWindow(double seconds);
  PhSpectrumScale scale() const;
  void setScale(PhSpectrumScale scale);
  double floorLevel() const;
  void setFloorLevel(double decibels);

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  // Of what is wired there: one that hears a microphone needs no output.
  bool isListener() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
