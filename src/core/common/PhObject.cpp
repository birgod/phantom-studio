#include "PhObject.hpp"

PhObject::PhObject(int id) : _Id(id) {}

void PhObject::addProperty(const std::string &key, PhProperty *value) {
  _properties[key] = value;
}

const PhProperty *PhObject::getProperty(const std::string &key) const {
  if (auto it = _properties.find(key); it != _properties.end()) {
    return it->second;
  }
  return nullptr;
}
