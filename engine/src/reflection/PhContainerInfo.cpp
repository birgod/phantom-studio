#include "reflection/PhContainerInfo.hpp"

#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"

#include <functional>

struct PhContainerInfo::Impl {
  PhContainerType type;
  const std::type_info *containerType = nullptr;
  const std::type_info *elementTypeId = nullptr;
  const std::type_info *keyTypeId = nullptr;
  const std::type_info *valueTypeId = nullptr;
  PhTypeInfo *elementType = nullptr;
  PhTypeInfo *keyType = nullptr;
  PhTypeInfo *valueType = nullptr;
  const std::type_info *elementObjectTypeId = nullptr;
  const std::type_info *valueObjectTypeId = nullptr;
  bool holdsReferences = false;

  std::function<size_t(void *)> getSize;
  std::function<bool(void *)> isEmpty;
  std::function<void(void *)> clear;

  std::function<PhVariant(void *, size_t)> getAt;
  std::function<bool(void *, size_t, const PhVariant &)> setAt;
  std::function<bool(void *, const PhVariant &)> pushBack;
  std::function<void(void *, size_t)> eraseAt;

  std::function<PhVariant(void *, const PhVariant &)> getValue;
  std::function<bool(void *, const PhVariant &, const PhVariant &)> setValue;
  std::function<bool(void *, const PhVariant &)> hasKey;
  std::function<void(void *, const PhVariant &)> eraseKey;

  std::function<std::vector<PhVariant>(void *)> toVector;
  std::function<std::vector<PhVariant>(void *)> getKeys;
  std::function<PhVariant()> create;
};

PhContainerInfo::PhContainerInfo() : _impl(std::make_unique<Impl>()) {}
PhContainerInfo::~PhContainerInfo() = default;

PhContainerInfo::PhContainerInfo(const PhContainerInfo &other)
    : _impl(std::make_unique<Impl>(*other._impl)) {}

PhContainerInfo &PhContainerInfo::operator=(const PhContainerInfo &other) {
  if (this != &other) {
    _impl = std::make_unique<Impl>(*other._impl);
  }
  return *this;
}

PhContainerInfo::PhContainerInfo(PhContainerInfo &&) noexcept = default;
PhContainerInfo &
PhContainerInfo::operator=(PhContainerInfo &&) noexcept = default;

PhContainerType PhContainerInfo::type() const { return _impl->type; }

const std::type_info &PhContainerInfo::containerType() const {
  return *_impl->containerType;
}

const std::type_info *PhContainerInfo::elementTypeId() const {
  return _impl->elementTypeId;
}

const std::type_info *PhContainerInfo::keyTypeId() const {
  return _impl->keyTypeId;
}

const std::type_info *PhContainerInfo::valueTypeId() const {
  return _impl->valueTypeId;
}

size_t PhContainerInfo::getSize(void *ptr) const {
  return _impl->getSize ? _impl->getSize(ptr) : 0;
}

bool PhContainerInfo::isEmpty(void *ptr) const {
  return _impl->isEmpty ? _impl->isEmpty(ptr) : true;
}

void PhContainerInfo::clear(void *ptr) const {
  if (_impl->clear)
    _impl->clear(ptr);
}

PhVariant PhContainerInfo::getAt(void *ptr, size_t index) const {
  return _impl->getAt ? _impl->getAt(ptr, index) : PhVariant();
}

bool PhContainerInfo::setAt(void *ptr, size_t index,
                            const PhVariant &value) const {
  return _impl->setAt && _impl->setAt(ptr, index, value);
}

bool PhContainerInfo::pushBack(void *ptr, const PhVariant &value) const {
  return _impl->pushBack && _impl->pushBack(ptr, value);
}

void PhContainerInfo::eraseAt(void *ptr, size_t index) const {
  if (_impl->eraseAt)
    _impl->eraseAt(ptr, index);
}

PhVariant PhContainerInfo::getValue(void *ptr, const PhVariant &key) const {
  return _impl->getValue ? _impl->getValue(ptr, key) : PhVariant();
}

bool PhContainerInfo::setValue(void *ptr, const PhVariant &key,
                               const PhVariant &value) const {
  return _impl->setValue && _impl->setValue(ptr, key, value);
}

bool PhContainerInfo::hasKey(void *ptr, const PhVariant &key) const {
  return _impl->hasKey ? _impl->hasKey(ptr, key) : false;
}

void PhContainerInfo::eraseKey(void *ptr, const PhVariant &key) const {
  if (_impl->eraseKey)
    _impl->eraseKey(ptr, key);
}

std::vector<PhVariant> PhContainerInfo::toVector(void *ptr) const {
  return _impl->toVector ? _impl->toVector(ptr) : std::vector<PhVariant>{};
}

std::vector<PhVariant> PhContainerInfo::getKeys(void *ptr) const {
  return _impl->getKeys ? _impl->getKeys(ptr) : std::vector<PhVariant>{};
}

PhTypeInfo *PhContainerInfo::refType() const {
  if (!_impl->holdsReferences)
    return nullptr;
  return _impl->type == PhContainerType::Associative ? valueObjectType()
                                                     : elementObjectType();
}
void PhContainerInfo::setHoldsReferences(bool holds) {
  _impl->holdsReferences = holds;
}

void PhContainerInfo::setType(PhContainerType type) { _impl->type = type; }

void PhContainerInfo::setContainerType(const std::type_info *type) {
  _impl->containerType = type;
}

void PhContainerInfo::setElementTypeId(const std::type_info *typeId) {
  _impl->elementTypeId = typeId;
  _impl->elementType = nullptr;
}

void PhContainerInfo::setKeyTypeId(const std::type_info *typeId) {
  _impl->keyTypeId = typeId;
  _impl->keyType = nullptr;
}

void PhContainerInfo::setValueTypeId(const std::type_info *typeId) {
  _impl->valueTypeId = typeId;
  _impl->valueType = nullptr;
}

void PhContainerInfo::setGetSize(std::function<size_t(void *)> func) {
  _impl->getSize = std::move(func);
}

void PhContainerInfo::setIsEmpty(std::function<bool(void *)> func) {
  _impl->isEmpty = std::move(func);
}

void PhContainerInfo::setClear(std::function<void(void *)> func) {
  _impl->clear = std::move(func);
}

void PhContainerInfo::setGetAt(std::function<PhVariant(void *, size_t)> func) {
  _impl->getAt = std::move(func);
}

void PhContainerInfo::setSetAt(
    std::function<bool(void *, size_t, const PhVariant &)> func) {
  _impl->setAt = std::move(func);
}

void PhContainerInfo::setPushBack(
    std::function<bool(void *, const PhVariant &)> func) {
  _impl->pushBack = std::move(func);
}

void PhContainerInfo::setEraseAt(std::function<void(void *, size_t)> func) {
  _impl->eraseAt = std::move(func);
}

void PhContainerInfo::setGetValue(
    std::function<PhVariant(void *, const PhVariant &)> func) {
  _impl->getValue = std::move(func);
}

void PhContainerInfo::setSetValue(
    std::function<bool(void *, const PhVariant &, const PhVariant &)> func) {
  _impl->setValue = std::move(func);
}

void PhContainerInfo::setHasKey(
    std::function<bool(void *, const PhVariant &)> func) {
  _impl->hasKey = std::move(func);
}

void PhContainerInfo::setEraseKey(
    std::function<void(void *, const PhVariant &)> func) {
  _impl->eraseKey = std::move(func);
}

void PhContainerInfo::setToVector(
    std::function<std::vector<PhVariant>(void *)> func) {
  _impl->toVector = std::move(func);
}

void PhContainerInfo::setGetKeys(
    std::function<std::vector<PhVariant>(void *)> func) {
  _impl->getKeys = std::move(func);
}

void PhContainerInfo::setCreate(std::function<PhVariant()> func) {
  _impl->create = std::move(func);
}

PhVariant PhContainerInfo::create() const {
  return _impl->create ? _impl->create() : PhVariant();
}

PhTypeInfo *PhContainerInfo::elementType() const {
  if (!_impl->elementType && _impl->elementTypeId)
    _impl->elementType = PhTypeRegistry::findType(_impl->elementTypeId);
  return _impl->elementType;
}

PhTypeInfo *PhContainerInfo::keyType() const {
  if (!_impl->keyType && _impl->keyTypeId)
    _impl->keyType = PhTypeRegistry::findType(_impl->keyTypeId);
  return _impl->keyType;
}

PhTypeInfo *PhContainerInfo::valueType() const {
  if (!_impl->valueType && _impl->valueTypeId)
    _impl->valueType = PhTypeRegistry::findType(_impl->valueTypeId);
  return _impl->valueType;
}

void PhContainerInfo::setElementObjectTypeId(const std::type_info *typeId) {
  _impl->elementObjectTypeId = typeId;
}

void PhContainerInfo::setValueObjectTypeId(const std::type_info *typeId) {
  _impl->valueObjectTypeId = typeId;
}

PhTypeInfo *PhContainerInfo::elementObjectType() const {
  return _impl->elementObjectTypeId
             ? PhTypeRegistry::findType(_impl->elementObjectTypeId)
             : nullptr;
}

PhTypeInfo *PhContainerInfo::valueObjectType() const {
  return _impl->valueObjectTypeId
             ? PhTypeRegistry::findType(_impl->valueObjectTypeId)
             : nullptr;
}
