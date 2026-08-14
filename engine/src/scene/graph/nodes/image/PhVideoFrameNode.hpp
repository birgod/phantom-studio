#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>

class PhMovieResource;

// Source node: references a media file and owns a PhMediaPlayer that decodes it,
// emitting the current frame as a CPU image (plus playing/position). Drives the
// player's lifecycle so the graph can play video on its own.
class PH_API PhVideoFrameNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVideoFrameNode();
  ~PhVideoFrameNode() override;

  PhSharedRef<PhMovieResource> source() const;
  void setSource(PhSharedRef<PhMovieResource> source);

  bool playOnStart() const;
  void setPlayOnStart(bool playOnStart);

  void process() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
