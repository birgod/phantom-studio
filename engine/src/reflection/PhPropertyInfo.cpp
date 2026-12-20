#include "reflection/PhPropertyInfo.hpp"

#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "reflection/PhVariantCast.hpp"

#include <exception>
#include <format>
#include <unordered_map>

namespace {
std::string propertyName(const std::string &name) {
  return name.empty() ? "<unnamed>" : name;
}
} // namespace

struct PhPropertyInfo::Impl {
  std::string name;
  PhTypeInfo *type = nullptr;
  const std::type_info *typeId = nullptr;
  PhTypeInfo *elementRefType = nullptr;
  bool reference = false;
  std::function<PhVariant(void *)> getter;
  Setter setter;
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
    : PhMetadataHolder(other), _impl(std::make_unique<Impl>(*other._impl)) {}

PhPropertyInfo &PhPropertyInfo::operator=(const PhPropertyInfo &other) {
  if (this != &other) {
    PhMetadataHolder::operator=(other);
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
    if (_impl->setter(object, value))
      return PhPropertyResult::ok();
    return PhPropertyResult::fail(std::format(
        "Property '{}' type mismatch: expected {}, got {}",
        propertyName(_impl->name),
        type() ? PhVariantCast::describe(type()->typeInfo()) : "<unknown>",
        PhVariantCast::describe(value)));
  } catch (const std::exception &e) {
    return PhPropertyResult::fail(std::format(
        "Property '{}' setter threw: {}", propertyName(_impl->name), e.what()));
  } catch (...) {
    return PhPropertyResult::fail(
        std::format("Property '{}' setter threw an unknown exception",
                    propertyName(_impl->name)));
  }
}

const std::string &PhPropertyInfo::name() const { return _impl->name; }
void PhPropertyInfo::setName(const std::string &name) { _impl->name = name; }

PhTypeInfo *PhPropertyInfo::type() const {
  if (!_impl->type && _impl->typeId)
    _impl->type = PhTypeRegistry::findType(_impl->typeId);
  return _impl->type;
}
void PhPropertyInfo::setType(PhTypeInfo *type) { _impl->type = type; }
void PhPropertyInfo::setTypeId(const std::type_info *typeId) {
  _impl->typeId = typeId;
}
bool PhPropertyInfo::holdsAnything() const {
  return _impl->typeId && *_impl->typeId == typeid(PhVariant);
}

PhTypeInfo *PhPropertyInfo::refType() const {
  return _impl->reference ? type() : nullptr;
}
PhTypeInfo *PhPropertyInfo::elementRefType() const {
  if (_impl->elementRefType)
    return _impl->elementRefType;
  PhTypeInfo *container = type();
  return container && container->isContainer()
             ? container->containerInfo()->refType()
             : nullptr;
}
PhEnumInfo *PhPropertyInfo::enumInfo() const {
  PhTypeInfo *declared = type();
  return declared ? declared->enumInfo() : nullptr;
}
void PhPropertyInfo::setReference(bool reference) {
  _impl->reference = reference;
}
void PhPropertyInfo::setElementRefType(PhTypeInfo *type) {
  _impl->elementRefType = type;
}

const std::function<PhVariant(void *)> &PhPropertyInfo::getter() const {
  return _impl->getter;
}
void PhPropertyInfo::setGetter(std::function<PhVariant(void *)> func) {
  _impl->getter = std::move(func);
}

const PhPropertyInfo::Setter &PhPropertyInfo::setter() const {
  return _impl->setter;
}
void PhPropertyInfo::setSetter(Setter func) { _impl->setter = std::move(func); }

bool PhPropertyInfo::isReadOnly() const { return !_impl->setter; }

PH_REGISTRATION {
  PhType<PhPropertyResult>("PropertyResult")
      .module("Reflection")
      .constructor<>()
      .property("success", &PhPropertyResult::success)
      .property("value", &PhPropertyResult::value)
      .property("diagnostic", &PhPropertyResult::diagnostic);
}
