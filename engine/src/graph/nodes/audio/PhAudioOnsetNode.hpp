#pragma once

#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Fires when something begins in a sound: a drum, a note, a word. For a light
// or a cut on the beat; it sees each one, however short, and tells of those
// between two frames with one pulse.
//
// It takes either kind of sound there is in a graph, as an Audio Spectrum does.
class PH_API PhAudioOnsetNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioOnsetNode();
  ~PhAudioOnsetNode() override;

  double sensitivity() const;
  void setSensitivity(double sensitivity);
  double gap() const;
  void setGap(double seconds);

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override;

protected:
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
