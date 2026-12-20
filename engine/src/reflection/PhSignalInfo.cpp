#include "reflection/PhSignalInfo.hpp"

#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

struct PhSignalInfo::Impl {
  std::string name;
  const std::type_info *eventTypeId = nullptr;
  PhTypeInfo *eventType = nullptr;
  std::function<uint64_t(void *, std::function<void(const void *)>)> connectFn;
  std::function<void(void *, uint64_t)> disconnectFn;
  std::function<PhVariant(const void *)> copyEventFn;
};

PhSignalInfo::PhSignalInfo() : _impl(std::make_unique<Impl>()) {}
PhSignalInfo::~PhSignalInfo() = default;

PhSignalInfo::PhSignalInfo(const PhSignalInfo &other)
    : PhMetadataHolder(other), _impl(std::make_unique<Impl>(*other._impl)) {}

PhSignalInfo &PhSignalInfo::operator=(const PhSignalInfo &other) {
  if (this != &other) {
    PhMetadataHolder::operator=(other);
    *_impl = *other._impl;
  }
  return *this;
}

PhSignalInfo::PhSignalInfo(PhSignalInfo &&) noexcept = default;
PhSignalInfo &PhSignalInfo::operator=(PhSignalInfo &&) noexcept = default;

const std::string &PhSignalInfo::name() const { return _impl->name; }
void PhSignalInfo::setName(const std::string &name) { _impl->name = name; }

const std::type_info *PhSignalInfo::eventTypeId() const {
  return _impl->eventTypeId;
}
void PhSignalInfo::setEventTypeId(const std::type_info *typeId) {
  _impl->eventTypeId = typeId;
  _impl->eventType = nullptr;
}
void PhSignalInfo::setEventType(PhTypeInfo *type) {
  _impl->eventTypeId = type && !PhTypeRegistry::isDynamicType(type)
                           ? &type->typeInfo()
                           : nullptr;
  _impl->eventType = type;
}
PhTypeInfo *PhSignalInfo::eventType() const {
  if (!_impl->eventType && _impl->eventTypeId)
    _impl->eventType = PhTypeRegistry::findType(_impl->eventTypeId);
  return _impl->eventType;
}

void PhSignalInfo::setConnect(
    std::function<uint64_t(void *, std::function<void(const void *)>)> fn) {
  _impl->connectFn = std::move(fn);
}

void PhSignalInfo::setDisconnect(std::function<void(void *, uint64_t)> fn) {
  _impl->disconnectFn = std::move(fn);
}

void PhSignalInfo::setCopyEvent(std::function<PhVariant(const void *)> fn) {
  _impl->copyEventFn = std::move(fn);
}

PhVariant PhSignalInfo::copyEvent(const void *event) const {
  return event && _impl->copyEventFn ? _impl->copyEventFn(event) : PhVariant();
}

uint64_t
PhSignalInfo::connect(void *object,
                      std::function<void(const void *)> callback) const {
  if (!_impl->connectFn)
    return 0;
  return _impl->connectFn(object, std::move(callback));
}

void PhSignalInfo::disconnect(void *object, uint64_t connectionId) const {
  if (_impl->disconnectFn)
    _impl->disconnectFn(object, connectionId);
}
