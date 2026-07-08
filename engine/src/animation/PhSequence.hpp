#pragma once

#include "PhAnimationClip.hpp"
#include "PhApi.hpp"
#include <vector>

// One clip placed on the sequence timeline: an embedded clip plus where it
// starts and how fast it plays. Its footprint on the sequence timeline is
// clip.effectiveDuration() / timeScale.
struct PH_API PhSequenceItem {
  PhAnimationClip clip;
  double start = 0.0;     // seconds on the sequence timeline
  double timeScale = 1.0; // >1 plays faster (shorter footprint)

  PhSequenceItem() = default;
  double duration() const;
  // Map a sequence-timeline time to this item's local clip time.
  double localTime(double time) const;
  bool activeAt(double time) const;
};

// Arranges several clips on one timeline (NLE / Unity-Timeline style). Same
// sampleAll(t) contract as PhAnimationClip, so a player/binding layer can drive
// either. Overlapping items layer by order: a later item overrides an earlier
// one for the same property path.
class PH_API PhSequence {
public:
  using Sample = PhAnimationClip::Sample;

  PhSequence() = default;

  const std::vector<PhSequenceItem> &items() const { return _items; }
  std::vector<PhSequenceItem> getItems() const { return _items; }
  void setItems(std::vector<PhSequenceItem> items) { _items = std::move(items); }
  PhSequenceItem &addItem(PhAnimationClip clip, double start,
                          double timeScale = 1.0);
  void clear() { _items.clear(); }

  double duration() const { return _duration; }
  void setDuration(double duration) { _duration = duration; }
  // Explicit duration when > 0, else the end of the last item.
  double effectiveDuration() const;

  // Combined property samples at time t (later items override by path).
  std::vector<Sample> sampleAll(double time) const;

private:
  std::vector<PhSequenceItem> _items;
  double _duration = 0.0;
};
