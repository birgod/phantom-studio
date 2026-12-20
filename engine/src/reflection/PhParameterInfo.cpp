#include "reflection/PhParameterInfo.hpp"

#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

#include <unordered_map>
#include <utility>

struct PhParameterInfo::Impl {
  std::string name;
  const std::type_info *typeId = nullptr;
  PhTypeInfo *type = nullptr;
  PhParameterDirection direction = PhParameterDirection::In;
  bool hasDefault = false;
  PhVariant defaultValue;
};

PhParameterInfo::PhParameterInfo() : _impl(std::make_unique<Impl>()) {}
PhParameterInfo::~PhParameterInfo() = default;

PhParameterInfo::PhParameterInfo(const PhParameterInfo &other)
    : PhMetadataHolder(other), _impl(std::make_unique<Impl>(*other._impl)) {}

PhParameterInfo &PhParameterInfo::operator=(const PhParameterInfo &other) {
  if (this != &other) {
    PhMetadataHolder::operator=(other);
    _impl = std::make_unique<Impl>(*other._impl);
  }
  return *this;
}

PhParameterInfo::PhParameterInfo(PhParameterInfo &&) noexcept = default;
PhParameterInfo &
PhParameterInfo::operator=(PhParameterInfo &&) noexcept = default;

const std::string &PhParameterInfo::name() const { return _impl->name; }

void PhParameterInfo::setName(std::string name) {
  _impl->name = std::move(name);
}

const std::type_info *PhParameterInfo::typeId() const { return _impl->typeId; }

void PhParameterInfo::setTypeId(const std::type_info *typeId) {
  _impl->typeId = typeId;
  _impl->type = nullptr;
}

PhTypeInfo *PhParameterInfo::type() const {
  if (!_impl->type && _impl->typeId)
    _impl->type = PhTypeRegistry::findType(_impl->typeId);
  return _impl->type;
}

PhEnumInfo *PhParameterInfo::enumInfo() const {
  PhTypeInfo *declared = type();
  return declared ? declared->enumInfo() : nullptr;
}

PhParameterDirection PhParameterInfo::direction() const {
  return _impl->direction;
}

void PhParameterInfo::setDirection(PhParameterDirection direction) {
  _impl->direction = direction;
}

bool PhParameterInfo::hasDefaultValue() const { return _impl->hasDefault; }

const PhVariant &PhParameterInfo::defaultValue() const {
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
