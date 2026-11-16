#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

class PhMicrophoneResource;

// Source node: taps a referenced microphone / audio input device and emits the
// captured audio as graph-rate PhAudioBuffer blocks. Activates the device while
// the graph is live (like the sensor nodes for cameras).
class PH_API PhMicrophoneNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMicrophoneNode();
  ~PhMicrophoneNode() override;

  PhRef<PhMicrophoneResource> microphone() const;
  void setMicrophone(PhRef<PhMicrophoneResource> microphone);

  void process() override;

protected:
};
