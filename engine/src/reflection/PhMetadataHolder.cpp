#include "PhMetadataHolder.hpp"

struct PhMetadataHolder::Impl {
  PhStringMap<PhVariant> metadata;
};

PhMetadataHolder::PhMetadataHolder() : _impl(std::make_unique<Impl>()) {}

PhMetadataHolder::~PhMetadataHolder() = default;

PhMetadataHolder::PhMetadataHolder(const PhMetadataHolder &other)
    : _impl(std::make_unique<Impl>(*other._impl)) {}

PhMetadataHolder &PhMetadataHolder::operator=(const PhMetadataHolder &other) {
  if (this != &other)
    *_impl = *other._impl;
  return *this;
}

PhMetadataHolder::PhMetadataHolder(PhMetadataHolder &&) noexcept = default;

PhMetadataHolder &
PhMetadataHolder::operator=(PhMetadataHolder &&) noexcept = default;

void PhMetadataHolder::addMetadata(std::string_view key, PhVariant value) {
  _impl->metadata[std::string(key)] = std::move(value);
}

PhVariant PhMetadataHolder::getMetadata(std::string_view key) const {
  auto it = _impl->metadata.find(key);
  return it != _impl->metadata.end() ? it->second : PhVariant();
}

bool PhMetadataHolder::hasMetadata(std::string_view key) const {
  return _impl->metadata.contains(key);
}

std::vector<std::string> PhMetadataHolder::getMetadataKeys() const {
  std::vector<std::string> keys;
  keys.reserve(_impl->metadata.size());
  for (const auto &[key, value] : _impl->metadata)
    keys.push_back(key);
  return keys;
}

const PhStringMap<PhVariant> &PhMetadataHolder::getAllMetadata() const {
  return _impl->metadata;
}
