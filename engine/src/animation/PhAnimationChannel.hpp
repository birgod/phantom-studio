#pragma once

#include "animation/PhKeyframe.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <vector>

// A single scalar animation curve: a time-sorted list of keyframes that
// evaluates to one double at any time. The atom of animation; composite
// properties (vectors, colours, quaternions) are driven by several channels
// recombined by a PhAnimationValueAdapter.
class PH_API PhAnimationChannel {
public:
  PhAnimationChannel() = default;

  const std::vector<PhKeyframe> &keys() const { return _keys; }
  // Reflection/serialization access (value-object container).
  void setKeys(std::vector<PhKeyframe> keys);

  bool empty() const { return _keys.empty(); }
  size_t keyCount() const { return _keys.size(); }

  double startTime() const;
  double endTime() const;

  // Insert keeping time order; a key at an existing time replaces it. Returns
  // the index of the inserted/updated key.
  size_t insertKey(const PhKeyframe &key);
  void removeKey(size_t index);
  void clear() { _keys.clear(); }

  // Value at time t. Ends are held (clamped) beyond the first/last key.
  double evaluate(double time) const;

  // Where time t is among the keys, whatever their values: on the way from the
  // key passed last (the first one, before any) to the next.
  struct Place {
    size_t key = 0;
    double part = 0.0;     // of the time between the two, 0..1
    double progress = 0.0; // and of the way; past either end with some eases
  };
  Place placeAt(double time) const;

private:
  void sort();
  Place segmentAt(double time) const;

  std::vector<PhKeyframe> _keys; // time ascending
};
