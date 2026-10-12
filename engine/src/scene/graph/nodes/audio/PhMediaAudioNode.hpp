#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhRef.hpp"
#include "PhTransportProvider.hpp"
#include <memory>

class PhMovieResource;

// Source node: references a media file and owns a PhMediaPlayer, tapping the
// audio it plays out to the device and emitting it as graph-rate PhAudioBuffer
// blocks (the audio analog of PhVideoFrameNode). Plays the player while live.
class PH_API PhMediaAudioNode : public PhGraphNode, public PhTransportProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMediaAudioNode();
  ~PhMediaAudioNode() override;

  PhSharedRef<PhMovieResource> source() const;
  void setSource(PhSharedRef<PhMovieResource> source);

  bool playOnStart() const;
  void setPlayOnStart(bool playOnStart);

  void process() override;

  // The owned player, so a Transport node or a timeline can drive it.
  PhTransport *transport() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
