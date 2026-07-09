#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>

class PhMediaPlayerResource;

// Source node: taps the audio a referenced media player plays out to the device
// and emits it as graph-rate PhAudioBuffer blocks (the audio analog of
// PhVideoFrameNode). Activates the player while the graph is live.
class PH_API PhMediaAudioNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMediaAudioNode();
  ~PhMediaAudioNode() override;

  PhSharedRef<PhMediaPlayerResource> player() const;
  void setPlayer(PhSharedRef<PhMediaPlayerResource> player);

  bool playOnStart() const;
  void setPlayOnStart(bool playOnStart);

  void process() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
