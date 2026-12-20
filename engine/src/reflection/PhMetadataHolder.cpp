#include "reflection/PhMetadataHolder.hpp"

#include "reflection/PhVariantCast.hpp"

#include <utility>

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

namespace {
template <typename T>
auto valueOr(const PhStringMap<PhVariant> &metadata, const PhMetaKey<T> &key) {
  if (const auto it = metadata.find(key.name); it != metadata.end())
    if (const auto value = PhVariantCast::convert<T>(it->second))
      return *value;
  return T(key.fallback);
}
} // namespace

bool PhMetadataHolder::meta(const PhMetaFlag &key) const {
  return valueOr(_impl->metadata, PhMetaKey<bool>{key.name});
}

bool PhMetadataHolder::meta(const PhMetaKey<bool> &key) const {
  return valueOr(_impl->metadata, key);
}

int64_t PhMetadataHolder::meta(const PhMetaKey<int64_t> &key) const {
  return valueOr(_impl->metadata, key);
}

double PhMetadataHolder::meta(const PhMetaKey<double> &key) const {
  return valueOr(_impl->metadata, key);
}

std::string PhMetadataHolder::meta(const PhMetaKey<std::string> &key) const {
  return valueOr(_impl->metadata, key);
}

PhVariant PhMetadataHolder::meta(const PhMetaKey<PhVariant> &key) const {
  const auto it = _impl->metadata.find(key.name);
  return it != _impl->metadata.end() ? it->second : PhVariant();
}

void PhMetadataHolder::setMeta(const PhMetaFlag &key) {
  setMetadata(key.name, true);
}

void PhMetadataHolder::setMeta(const PhMetaKey<bool> &key, bool value) {
  setMetadata(key.name, value);
}

void PhMetadataHolder::setMeta(const PhMetaKey<int64_t> &key, int64_t value) {
  setMetadata(key.name, value);
}

void PhMetadataHolder::setMeta(const PhMetaKey<double> &key, double value) {
  setMetadata(key.name, value);
}

void PhMetadataHolder::setMeta(const PhMetaKey<std::string> &key,
                               std::string_view value) {
  setMetadata(key.name, std::string(value));
}

void PhMetadataHolder::setMeta(const PhMetaKey<PhVariant> &key,
                               const PhVariant &value) {
  setMetadata(key.name, value);
}

const PhStringMap<PhVariant> &PhMetadataHolder::metadata() const {
  return _impl->metadata;
}

void PhMetadataHolder::setMetadata(std::string_view name, PhVariant value) {
  _impl->metadata.insert_or_assign(std::string(name), std::move(value));
}

void PhMetadataHolder::removeMetadata(std::string_view name) {
  if (const auto it = _impl->metadata.find(name); it != _impl->metadata.end())
    _impl->metadata.erase(it);
}
