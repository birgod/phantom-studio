#include "PhParameterInfo.hpp"
#include <unordered_map>
#include <utility>

struct PhParameterInfo::Impl {
  std::string name;
  const std::type_info *type = nullptr;
  PhParameterDirection direction = PhParameterDirection::In;
  bool hasDefault = false;
  PhVariant defaultValue;
  std::unordered_map<std::string, PhVariant> metadata;
};

PhParameterInfo::PhParameterInfo() : _impl(std::make_unique<Impl>()) {}
PhParameterInfo::~PhParameterInfo() = default;

PhParameterInfo::PhParameterInfo(const PhParameterInfo &other)
    : _impl(std::make_unique<Impl>(*other._impl)) {}

PhParameterInfo &PhParameterInfo::operator=(const PhParameterInfo &other) {
  if (this != &other)
    _impl = std::make_unique<Impl>(*other._impl);
  return *this;
}

PhParameterInfo::PhParameterInfo(PhParameterInfo &&) noexcept = default;
PhParameterInfo &
PhParameterInfo::operator=(PhParameterInfo &&) noexcept = default;

const std::string &PhParameterInfo::getName() const { return _impl->name; }

void PhParameterInfo::setName(std::string name) {
  _impl->name = std::move(name);
}

const std::type_info *PhParameterInfo::getType() const { return _impl->type; }

void PhParameterInfo::setType(const std::type_info *type) {
  _impl->type = type;
}

PhParameterDirection PhParameterInfo::getDirection() const {
  return _impl->direction;
}

void PhParameterInfo::setDirection(PhParameterDirection direction) {
  _impl->direction = direction;
}

bool PhParameterInfo::hasDefaultValue() const { return _impl->hasDefault; }

const PhVariant &PhParameterInfo::getDefaultValue() const {
  return _impl->defaultValue;
}

void PhParameterInfo::setDefaultValue(PhVariant value) {
  _impl->defaultValue = std::move(value);
  _impl->hasDefault = true;
}

void PhParameterInfo::clearDefaultValue() {
  _impl->defaultValue = PhVariant();
  _impl->hasDefault = false;
}

void PhParameterInfo::addMetadata(std::string_view key, PhVariant value) {
  _impl->metadata[std::string(key)] = std::move(value);
}

PhVariant PhParameterInfo::getMetadata(std::string_view key) const {
  auto it = _impl->metadata.find(std::string(key));
  return it != _impl->metadata.end() ? it->second : PhVariant();
}

bool PhParameterInfo::hasMetadata(std::string_view key) const {
  return _impl->metadata.contains(std::string(key));
}

std::vector<std::string> PhParameterInfo::getMetadataKeys() const {
  std::vector<std::string> keys;
  keys.reserve(_impl->metadata.size());
  for (const auto &[key, _] : _impl->metadata)
    keys.push_back(key);
  return keys;
}
