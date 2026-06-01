#include "PhObject.hpp"
#include "PhRandom.hpp"
#include "PhReflection.hpp"
#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
std::atomic<int64_t> nextRuntimeId{1};
} // namespace

struct PhObject::Impl {
  std::string id;
  int64_t runtimeId = 0;
  std::string name;
  std::atomic<bool> enabled{true};
  std::atomic<uint64_t> revision{0};
  std::atomic<ChangeListenerId> nextListenerId{1};
  std::mutex listenersMutex;
  std::unordered_map<ChangeListenerId, ChangeListener> listeners;
  std::shared_ptr<std::atomic<PhObject *>> selfPtr;
};

PhObject::PhObject() : PhObject(PhRandom::randId()) {}

PhObject::PhObject(std::string id) : _impl(std::make_unique<Impl>()) {
  _impl->id = std::move(id);
  _impl->runtimeId = nextRuntimeId.fetch_add(1, std::memory_order_relaxed);
  _impl->selfPtr = std::make_shared<std::atomic<PhObject *>>(this);
}

PhObject::~PhObject() {
  if (_impl && _impl->selfPtr) {
    _impl->selfPtr->store(nullptr, std::memory_order_release);
  }
}

PhObject::PhObject(PhObject &&other) noexcept : _impl(std::move(other._impl)) {
  if (_impl && _impl->selfPtr) {
    _impl->selfPtr->store(this, std::memory_order_release);
  }
}

PhObject &PhObject::operator=(PhObject &&other) noexcept {
  if (this != &other) {
    if (_impl && _impl->selfPtr) {
      _impl->selfPtr->store(nullptr, std::memory_order_release);
    }
    _impl = std::move(other._impl);
    if (_impl && _impl->selfPtr) {
      _impl->selfPtr->store(this, std::memory_order_release);
    }
  }
  return *this;
}

std::weak_ptr<std::atomic<PhObject *>> PhObject::_weakCtrl() const {
  return _impl->selfPtr;
}

const std::string &PhObject::getId() const { return _impl->id; }

void PhObject::setId(std::string id) {
  if (_impl->id == id) {
    return;
  }
  _impl->id = std::move(id);
  notifyChanged("id");
}

int64_t PhObject::getRuntimeId() const { return _impl->runtimeId; }

const std::string &PhObject::getName() const { return _impl->name; }

void PhObject::setName(const std::string &name) {
  if (_impl->name == name) {
    return;
  }
  _impl->name = name;
  notifyChanged("name");
}

bool PhObject::isEnabled() const {
  return _impl->enabled.load(std::memory_order_acquire);
}

void PhObject::setEnabled(bool enabled) {
  const bool old = _impl->enabled.exchange(enabled, std::memory_order_acq_rel);
  if (old != enabled) {
    notifyChanged("enabled");
  }
}

uint64_t PhObject::getChangeRevision() const {
  return _impl->revision.load(std::memory_order_acquire);
}

PhObject::ChangeListenerId
PhObject::addChangeListener(ChangeListener listener) {
  if (!listener) {
    return 0;
  }

  const auto id = _impl->nextListenerId.fetch_add(1, std::memory_order_relaxed);
  std::lock_guard lock(_impl->listenersMutex);
  _impl->listeners.emplace(id, std::move(listener));
  return id;
}

void PhObject::removeChangeListener(ChangeListenerId id) {
  if (id == 0) {
    return;
  }

  std::lock_guard lock(_impl->listenersMutex);
  _impl->listeners.erase(id);
}

void PhObject::notifyChanged(std::string_view property) {
  ChangeEvent event;
  event.object = this;
  event.property = std::string(property);
  event.revision = _impl->revision.fetch_add(1, std::memory_order_acq_rel) + 1;

  std::vector<ChangeListener> listeners;
  {
    std::lock_guard lock(_impl->listenersMutex);
    listeners.reserve(_impl->listeners.size());
    for (const auto &[_, listener] : _impl->listeners) {
      listeners.push_back(listener);
    }
  }

  for (const auto &listener : listeners) {
    listener(event);
  }
}

bool PhObject::onEvent(const PhEvent &) { return false; }

PH_REGISTRATION {
  PhType<PhObject>("PhObject")
      .constructor<>()
      .constructor<std::string>()
      .property("id", &PhObject::getId, &PhObject::setId)
      .property_meta("editorVisible", false)
      .readonly_property("runtimeId", &PhObject::getRuntimeId)
      .property_meta("editorVisible", false)
      .property("name", &PhObject::getName, &PhObject::setName)
      .property("enabled", &PhObject::isEnabled, &PhObject::setEnabled);
}
