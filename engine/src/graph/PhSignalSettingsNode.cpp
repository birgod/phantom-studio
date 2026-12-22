#include "graph/PhSignalSettingsNode.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

struct PhSignalSettingsNode::Impl {
  std::vector<float> values;
  std::shared_ptr<PhAudioParameters> parameters;

  void publish() const { parameters->publish(values.data(), values.size()); }
};

PhSignalSettingsNode::PhSignalSettingsNode(const std::string &name,
                                           std::vector<float> settings)
    : _impl(std::make_unique<Impl>()) {
  _impl->values = std::move(settings);
  _impl->parameters = std::make_shared<PhAudioParameters>(_impl->values.size());
  _impl->publish();
  setName(name);
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
}

PhSignalSettingsNode::~PhSignalSettingsNode() = default;

std::shared_ptr<const PhAudioParameters>
PhSignalSettingsNode::parameters() const {
  return _impl->parameters;
}

float PhSignalSettingsNode::setting(size_t index) const {
  return _impl->values.at(index);
}

void PhSignalSettingsNode::setSetting(size_t index, float value, float least,
                                      float most, const char *property) {
  if (!std::isfinite(value))
    return;
  value = std::clamp(value, least, most);
  if (_impl->values.at(index) == value)
    return;
  _impl->values[index] = value;
  _impl->publish();
  notifyPropertyChanged(property);
}
