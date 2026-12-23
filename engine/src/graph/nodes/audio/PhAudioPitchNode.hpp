#pragma once

#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Which note a sound is, each frame, of one voice or instrument at a time: a
// picture that follows a singer, a synthesiser that is whistled to.
//
// It takes either kind of sound there is in a graph, as an Audio Spectrum does.
// While there is no note, it goes on giving the last one there was.
class PH_API PhAudioPitchNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioPitchNode();
  ~PhAudioPitchNode() override;

  double lowest() const;
  void setLowest(double hertz);
  double highest() const;
  void setHighest(double hertz);
  double clarity() const;
  void setClarity(double clarity);
  double quietest() const;
  void setQuietest(double decibels);

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
