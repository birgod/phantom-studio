#pragma once

#include "core/PhRef.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhNoteClipResource;

// Where in a piece somebody is who plays it (PhScoreFollower), for lights and
// pictures that go with them; and, leading, the music goes along: what a Note
// Clip Player plays of the same file accompanies them.
class PH_API PhScoreFollowerNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScoreFollowerNode();
  ~PhScoreFollowerNode() override;

  // What they play.
  PhRef<PhNoteClipResource> clip() const;
  void setClip(PhRef<PhNoteClipResource> clip);
  // Only that of one track, counted from 1; 0 is all.
  int track() const;
  void setTrack(int track);
  // The musical clock goes where they are and as fast, and stands still when
  // they wait.
  bool leads() const;
  void setLeads(bool leads);

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override { return true; }

protected:
  void onStart() override;
  void onStop() override;
};
