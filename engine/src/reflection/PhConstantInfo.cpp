#include "reflection/PhConstantInfo.hpp"

#include <utility>

struct PhConstantInfo::Impl {
  std::string name;
  PhVariant value;
  PhTypeInfo *type = nullptr;
};

PhConstantInfo::PhConstantInfo() : _impl(std::make_unique<Impl>()) {}

PhConstantInfo::PhConstantInfo(std::string_view name, PhVariant value,
                               PhTypeInfo *type)
    : _impl(std::make_unique<Impl>()) {
  _impl->name = name;
  _impl->value = std::move(value);
  _impl->type = type;
}

PhConstantInfo::~PhConstantInfo() = default;

PhConstantInfo::PhConstantInfo(const PhConstantInfo &other)
    : PhMetadataHolder(other), _impl(std::make_unique<Impl>(*other._impl)) {}

PhConstantInfo &PhConstantInfo::operator=(const PhConstantInfo &other) {
  if (this != &other) {
    PhMetadataHolder::operator=(other);
    _impl = std::make_unique<Impl>(*other._impl);
  }
  return *this;
}

PhConstantInfo::PhConstantInfo(PhConstantInfo &&) noexcept = default;
PhConstantInfo &PhConstantInfo::operator=(PhConstantInfo &&) noexcept = default;

const std::string &PhConstantInfo::getName() const { return _impl->name; }
void PhConstantInfo::setName(std::string name) {
  _impl->name = std::move(name);
}

const PhVariant &PhConstantInfo::getValue() const { return _impl->value; }
void PhConstantInfo::setValue(PhVariant value) {
  _impl->value = std::move(value);
}

PhTypeInfo *PhConstantInfo::getType() const { return _impl->type; }
void PhConstantInfo::setType(PhTypeInfo *type) { _impl->type = type; }
