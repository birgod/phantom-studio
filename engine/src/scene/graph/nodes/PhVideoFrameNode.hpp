#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>

class PhMediaPlayerResource;

// Source node: taps the current decoded frame of a referenced media player as a
// CPU image (plus playing/position). Drives the player's lifecycle like
// PhMediaPlayerComponent2d so the graph can play video on its own.
class PH_API PhVideoFrameNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVideoFrameNode();
  ~PhVideoFrameNode() override;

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
