#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>

class PhMicrophoneResource;

// Source node: taps a referenced microphone / audio input device and emits the
// captured audio as graph-rate PhAudioBuffer blocks. Activates the device while
// the graph is live (like PhWebCamImageNode for cameras).
class PH_API PhMicrophoneNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMicrophoneNode();
  ~PhMicrophoneNode() override;

  PhSharedRef<PhMicrophoneResource> microphone() const;
  void setMicrophone(PhSharedRef<PhMicrophoneResource> microphone);

  void process() override;

protected:
  void onLoad() override;
  void onUnload() override;
};
