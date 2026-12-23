#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// How loud a programme is, as broadcasters and streaming services measure it
// (PhAudioLoudness). It listens: it runs with nothing of its own wired on.
class PH_API PhSignalLoudnessNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalLoudnessNode();
  ~PhSignalLoudnessNode() override;

  // Measures anew from here on.
  void reset();

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override { return true; }

protected:
  void onStart() override;
};
