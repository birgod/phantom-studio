#pragma once

#include "animation/PhAnimationChannel.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <cstdint>
#include <string>
#include <vector>

class PhAnimationValueAdapter;

// The keys that something put on a track took the place of, for it to be taken
// off again. That is for as long as its own are as they were put: whoever puts
// it there keeps this, and asks before it goes by it.
struct PH_API PhReplacedKeys {
  std::string by;     // what is there now, as whoever put it there calls it
  double begin = 0.0; // of that, in seconds
  double end = 0.0;
  // From where on the keys are others, and up to where, both among them.
  double from = 0.0;
  double to = 0.0;
  // Those there were, for each channel of the property. No channels where they
  // are not kept: it is only known what the keys there are.
  std::vector<PhAnimationChannel> channels;
  // How far one whole of it goes, in the numbers of the property, for it to be
  // put elsewhere. None of one that is there instead of those keys: they go
  // where it goes.
  std::vector<double> way;
  // How the property is without it. Known where the keys there were are not.
  std::vector<double> rest;
  uint64_t made = 0; // tells those that were put from any others
};

// Animates one reflected property. Holds the property path and its reflected
// type name (which selects the value adapter) plus one channel per adapter
// channel. sample() recombines the channels into a value writable to the
// property.
class PH_API PhAnimationTrack {
public:
  PhAnimationTrack() = default;
  PhAnimationTrack(std::string path, std::string typeName)
      : _path(std::move(path)), _typeName(std::move(typeName)) {}

  const std::string &path() const { return _path; }
  void setPath(std::string path) { _path = std::move(path); }

  // Reflected type name of the target property ("float", "Vector3f", ...).
  const std::string &typeName() const { return _typeName; }
  void setTypeName(std::string typeName) { _typeName = std::move(typeName); }

  const std::vector<PhAnimationChannel> &channels() const { return _channels; }
  void setChannels(std::vector<PhAnimationChannel> channels) {
    _channels = std::move(channels);
  }
  PhAnimationChannel &channel(size_t index);
  void ensureChannels(size_t count);

  // Of what was put on it, the last one last. Playing goes by the keys alone.
  const std::vector<PhReplacedKeys> &replaced() const { return _replaced; }
  void setReplaced(std::vector<PhReplacedKeys> replaced) {
    _replaced = std::move(replaced);
  }

  double endTime() const;
  bool empty() const;

  // Value at time t, ready to write to the bound property. Invalid when the
  // track has no channels.
  PhVariant sample(double time) const;

  PhAnimationValueAdapter *adapter() const;

private:
  std::string _path;
  std::string _typeName;
  std::vector<PhAnimationChannel> _channels;
  std::vector<PhReplacedKeys> _replaced;
};
