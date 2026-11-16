#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Plays the sound that arrives on `audio`, in the order it comes: speech from
// a Text to Speech node, a clip, anything a node makes. Each buffer is heard
// after the one before it, on the named bus. `stop` drops what is waiting;
// `playing` is true while there is something left to hear, so a Voice
// Activity node can be told not to listen to it.
class PH_API PhAudioOutNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioOutNode();
  ~PhAudioOutNode() override;

  // Which mix it is heard on (PhAudioMixSettings). Empty = master.
  const std::string &bus() const;
  void setBus(const std::string &bus);
  float volume() const;
  void setVolume(float volume);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
