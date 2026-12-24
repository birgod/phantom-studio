#pragma once

#include "core/PhPlayPace.hpp"
#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhAudioClipResource;

// Plays an audio clip asset when the graph says so: the graph's own Audio
// Player, for a sound that answers a trigger and needs no scene to sit in.
// Owns a PhAudioPlayer on the named bus. Unlike a scene player it waits for
// its trigger by default.
class PH_API PhAudioPlayerNode : public PhGraphNode,
                                 public PhTransportProvider,
                                 public PhPaced {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void onPaceChanged(const PhPlayPace &pace, const char *property) override;
  const PhTransport *pacedPlayer() const override;

public:
  PhAudioPlayerNode();
  ~PhAudioPlayerNode() override;

  PhRef<PhAudioClipResource> clip() const;
  void setClip(PhRef<PhAudioClipResource> clip);

  // Which mix the clip is heard on (PhAudioMixSettings). Empty = master.
  const std::string &bus() const;
  void setBus(const std::string &bus);
  float volume() const;
  void setVolume(float volume);
  bool loop() const;
  void setLoop(bool loop);
  bool playOnStart() const;
  void setPlayOnStart(bool playOnStart);
  // The line of the music a pulse waits for (PhGraphTransportControl).
  const std::string &quantize() const;
  void setQuantize(const std::string &quantize);
  std::string quantizeOptions() const;

  void process() override;

  PhTransport *transport() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
