#pragma once

#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "math/PhTween.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class PhVariablesPresetResource;

// One step of a show: the preset it goes to, in how long, and whether the next
// one follows on its own.
struct PH_API PhCue {
  std::string name;
  // None for one that only sends its pulse.
  PhRef<PhVariablesPresetResource> preset;
  double duration = 0.0; // seconds
  PhTweenEasing easing = PhTweenEasing::SmoothStep;
  // Once this one is over the next starts by itself, after `wait` seconds.
  bool autoNext = false;
  double wait = 0.0;

  bool operator==(const PhCue &other) const;
};

// The cues of a show, one after another: each pulse at `next` starts the one
// that comes, and a cue may bring on the next by itself. `go` starts the one
// `cue` says, by its name or its number, the first being 1.
//
// Starting one sends `started` and the pulse of the output called what the cue
// is called, for what else is to happen then (a film, a sound, a light). `done`
// is when it has got to its preset, `ended` when the last of them has.
//
// One started while another is on its way takes over from where that has got
// to, and the other is never done.
class PH_API PhCueListNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCueListNode();
  ~PhCueListNode() override;

  std::vector<PhCue> cues() const;
  void setCues(const std::vector<PhCue> &cues);
  // After the last the first comes again.
  bool loop() const;
  void setLoop(bool loop);

  void process() override;
  bool needsGraphTick() const override;
  std::string failureMessage() const override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void syncPins();
  // The number of the cue after this one, 0 for none.
  size_t after(size_t number) const;
  // What `cue` says. Throws std::invalid_argument when there is none.
  size_t asked() const;
  void start(size_t number);
  void tell();
};
