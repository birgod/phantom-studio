#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhSignalGraphNode.hpp"

#include <memory>

// Places a signal somewhere around the listener.
//
// One source in, the whole speaker layout out. It is per-source on purpose:
// panning is linear, so several of these summed is the same as one renderer
// that knew about all of them, and the chain already sums buses.
//
// Direction and distance are parameters, which is the only way they can be
// followed at all -- a source that moves would otherwise recompile the chain
// every frame.
class PH_API PhSignalSpatializeNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalSpatializeNode();
  ~PhSignalSpatializeNode() override;

  // Radians, clockwise from straight ahead.
  float azimuth() const;
  void setAzimuth(float radians);
  // Radians, up from the horizon. Carried for backends that use it; the
  // builtin panner places speakers on a ring and ignores it.
  float elevation() const;
  void setElevation(float radians);
  // Metres. Attenuates by 1/d beyond a metre.
  float distance() const;
  void setDistance(float metres);
  float gain() const;
  void setGain(float gain);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  std::shared_ptr<const PhAudioParameters> parameters() const override;
  int outputChannels(int inputChannels, int deviceChannels) const override;
};
