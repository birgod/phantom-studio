#include "PhClass.hpp"

void PhClass::addProperty(const std::string &key, PhVariant *value) {
  _properties[key] = value;
}

const PhVariant *PhClass::getProperty(const std::string &key) const {
  if (auto it = _properties.find(key); it != _properties.end()) {
    return it->second;
  }
  return nullptr;
}
