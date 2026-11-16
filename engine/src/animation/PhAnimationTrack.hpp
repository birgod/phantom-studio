#pragma once

#include "animation/PhAnimationChannel.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <string>
#include <vector>

class PhAnimationValueAdapter;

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
  std::vector<PhAnimationChannel> getChannels() const { return _channels; }
  void setChannels(std::vector<PhAnimationChannel> channels) {
    _channels = std::move(channels);
  }
  PhAnimationChannel &channel(size_t index);
  void ensureChannels(size_t count);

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
};
