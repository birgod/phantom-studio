#include "PhPropertyInfo.hpp"
#include "PhReflection.hpp"
#include "PhTypeInfo.hpp"
#include "PhVariant.hpp"
#include <exception>
#include <format>
#include <unordered_map>

namespace {
std::string propertyName(const std::string &name) {
  return name.empty() ? "<unnamed>" : name;
}

std::string propertyTypeName(const PhTypeInfo *type) {
  return type ? type->getName() : "<unknown>";
}
} // namespace

struct PhPropertyInfo::Impl {
  std::string name;
  PhTypeInfo *type = nullptr;
  std::function<PhVariant(void *)> getter;
  std::function<void(void *, const PhVariant &)> setter;
  std::unordered_map<std::string, PhVariant> metadata;
};

PhPropertyResult PhPropertyResult::ok(PhVariant value) {
  PhPropertyResult result;
  result.success = true;
  result.value = std::move(value);
  return result;
}

PhPropertyResult PhPropertyResult::fail(std::string diagnostic) {
  PhPropertyResult result;
  result.success = false;
  result.diagnostic = std::move(diagnostic);
  return result;
}

PhPropertyInfo::PhPropertyInfo() : _impl(std::make_unique<Impl>()) {}
PhPropertyInfo::~PhPropertyInfo() = default;

PhPropertyInfo::PhPropertyInfo(const PhPropertyInfo &other)
    : _impl(std::make_unique<Impl>(*other._impl)) {}

PhPropertyInfo &PhPropertyInfo::operator=(const PhPropertyInfo &other) {
  if (this != &other) {
    _impl = std::make_unique<Impl>(*other._impl);
  }
  return *this;
}

PhPropertyInfo::PhPropertyInfo(PhPropertyInfo &&) noexcept = default;
PhPropertyInfo &PhPropertyInfo::operator=(PhPropertyInfo &&) noexcept = default;

bool PhPropertyInfo::isValid() const noexcept {
  return _impl && !_impl->name.empty() && _impl->type != nullptr &&
         _impl->getter != nullptr;
}

PhVariant PhPropertyInfo::getValue(void *object) const {
  return tryGetValue(object).value;
}

bool PhPropertyInfo::setValue(void *object, const PhVariant &value) {
  return trySetValue(object, value).success;
}

PhPropertyResult PhPropertyInfo::tryGetValue(void *object) const {
  if (!object) {
    return PhPropertyResult::fail(
        std::format("Property '{}' requires an object instance",
                    propertyName(_impl->name)));
  }
  if (!_impl->getter) {
    return PhPropertyResult::fail(
        std::format("Property '{}' has no getter", propertyName(_impl->name)));
  }

  try {
    return PhPropertyResult::ok(_impl->getter(object));
  } catch (const std::exception &e) {
    return PhPropertyResult::fail(std::format(
        "Property '{}' getter threw: {}", propertyName(_impl->name), e.what()));
  } catch (...) {
    return PhPropertyResult::fail(
        std::format("Property '{}' getter threw an unknown exception",
                    propertyName(_impl->name)));
  }
}

PhPropertyResult PhPropertyInfo::trySetValue(void *object,
                                             const PhVariant &value) const {
  if (!object) {
    return PhPropertyResult::fail(
        std::format("Property '{}' requires an object instance",
                    propertyName(_impl->name)));
  }
  if (!_impl->setter) {
    return PhPropertyResult::fail(
        std::format("Property '{}' is read-only", propertyName(_impl->name)));
  }

  try {
    _impl->setter(object, value);
    return PhPropertyResult::ok();
  } catch (const std::bad_variant_access &) {
    return PhPropertyResult::fail(
        std::format("Property '{}' type mismatch: expected {}, got {}",
                    propertyName(_impl->name), propertyTypeName(_impl->type),
                    value.getTypeInfo().name()));
  } catch (const std::exception &e) {
    return PhPropertyResult::fail(std::format(
        "Property '{}' setter threw: {}", propertyName(_impl->name), e.what()));
  } catch (...) {
    return PhPropertyResult::fail(
        std::format("Property '{}' setter threw an unknown exception",
                    propertyName(_impl->name)));
  }
}

const std::string &PhPropertyInfo::getName() const { return _impl->name; }
void PhPropertyInfo::setName(const std::string &name) { _impl->name = name; }

PhTypeInfo *PhPropertyInfo::getType() const { return _impl->type; }
void PhPropertyInfo::setType(PhTypeInfo *type) { _impl->type = type; }

const std::function<PhVariant(void *)> &PhPropertyInfo::getGetter() const {
  return _impl->getter;
}
void PhPropertyInfo::setGetter(std::function<PhVariant(void *)> func) {
  _impl->getter = std::move(func);
}

const std::function<void(void *, const PhVariant &)> &
PhPropertyInfo::getSetter() const {
  return _impl->setter;
}
void PhPropertyInfo::setSetter(
    std::function<void(void *, const PhVariant &)> func) {
  _impl->setter = std::move(func);
}

bool PhPropertyInfo::isReadOnly() const { return !_impl->setter; }

void PhPropertyInfo::addMetadata(std::string_view key, const PhVariant &value) {
  _impl->metadata[std::string(key)] = value;
}

PhVariant PhPropertyInfo::getMetadata(std::string_view key) const {
  auto it = _impl->metadata.find(std::string(key));
  return it != _impl->metadata.end() ? it->second : PhVariant();
}

bool PhPropertyInfo::hasMetadata(std::string_view key) const {
  return _impl->metadata.count(std::string(key)) > 0;
}

std::vector<std::string> PhPropertyInfo::getMetadataKeys() const {
  std::vector<std::string> keys;
  keys.reserve(_impl->metadata.size());
  for (const auto &[k, _] : _impl->metadata)
    keys.push_back(k);
  return keys;
}

PH_REGISTRATION {
  PhType<PhPropertyResult>("PhPropertyResult")
      .constructor<>()
      .property("success", &PhPropertyResult::success)
      .property("value", &PhPropertyResult::value)
      .property("diagnostic", &PhPropertyResult::diagnostic);
}
