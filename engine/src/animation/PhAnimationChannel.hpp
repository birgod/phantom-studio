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
  std::vector<PhKeyframe> getKeys() const { return _keys; }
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

private:
  void sort();
  // Auto/Catmull slope (value per second) at key index i.
  double autoSlope(size_t i) const;

  std::vector<PhKeyframe> _keys; // time ascending
};
