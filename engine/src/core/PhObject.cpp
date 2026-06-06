#include "PhObject.hpp"
#include "PhObjectRegistry.hpp"
#include "PhRandom.hpp"
#include "PhReflection.hpp"
#include <atomic>
#include <string>
#include <utility>

namespace {
std::atomic<int64_t> nextRuntimeId{1};
} // namespace

struct PhObject::Impl {
  std::string id;
  int64_t runtimeId = 0;
  std::string name;
  std::atomic<uint64_t> revision{0};
  PhSignal<PhPropertyChangeEvent> propertyChanged;
  std::shared_ptr<std::atomic<PhObject *>> selfPtr;
};

PhObject::PhObject() : PhObject(PhRandom::randId()) {}

PhObject::PhObject(std::string id) : _impl(std::make_unique<Impl>()) {
  _impl->id = std::move(id);
  _impl->runtimeId = nextRuntimeId.fetch_add(1, std::memory_order_relaxed);
  _impl->selfPtr = std::make_shared<std::atomic<PhObject *>>(this);
  PhObjectRegistry::registerObject(_impl->id, this);
}

PhObject::~PhObject() {
  if (_impl) {
    PhObjectRegistry::unregisterObject(_impl->id, this);
    if (_impl->selfPtr) {
      _impl->selfPtr->store(nullptr, std::memory_order_release);
    }
  }
}

PhObject::PhObject(PhObject &&other) noexcept : _impl(std::move(other._impl)) {
  if (_impl) {
    if (_impl->selfPtr) {
      _impl->selfPtr->store(this, std::memory_order_release);
    }
    PhObjectRegistry::registerObject(_impl->id, this); // re-point id -> this
  }
}

PhObject &PhObject::operator=(PhObject &&other) noexcept {
  if (this != &other) {
    if (_impl) {
      PhObjectRegistry::unregisterObject(_impl->id, this);
      if (_impl->selfPtr) {
        _impl->selfPtr->store(nullptr, std::memory_order_release);
      }
    }
    _impl = std::move(other._impl);
    if (_impl) {
      if (_impl->selfPtr) {
        _impl->selfPtr->store(this, std::memory_order_release);
      }
      PhObjectRegistry::registerObject(_impl->id, this);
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
  PhObjectRegistry::unregisterObject(_impl->id, this);
  _impl->id = std::move(id);
  PhObjectRegistry::registerObject(_impl->id, this);
  notifyPropertyChanged("id");
}

int64_t PhObject::getRuntimeId() const { return _impl->runtimeId; }

const std::string &PhObject::getName() const { return _impl->name; }

void PhObject::setName(const std::string &name) {
  if (_impl->name == name) {
    return;
  }
  _impl->name = name;
  notifyPropertyChanged("name");
}

uint64_t PhObject::getPropertyRevision() const {
  return _impl->revision.load(std::memory_order_acquire);
}

PhObject::PropertyChangeConnectionId
PhObject::onPropertyChanged(PropertyChangeCallback callback) {
  return _impl->propertyChanged.connect(std::move(callback));
}

void PhObject::disconnectPropertyChanged(PropertyChangeConnectionId id) {
  _impl->propertyChanged.disconnect(id);
}

void PhObject::notifyPropertyChanged(std::string_view property) {
  PhPropertyChangeEvent event;
  event.object = this;
  event.propertyPath = std::string(property);
  event.revision = _impl->revision.fetch_add(1, std::memory_order_acq_rel) + 1;
  _impl->propertyChanged.notify(event);
}

PH_REGISTRATION {
  PhType<PhPropertyChangeEvent>("PhPropertyChangeEvent")
      .property("propertyPath",
                [](const PhPropertyChangeEvent &e) { return e.propertyPath; },
                [](PhPropertyChangeEvent &e, const std::string &v) {
                  e.propertyPath = v;
                })
      .readonly_property("revision",
                         [](const PhPropertyChangeEvent &e) -> uint64_t {
                           return e.revision;
                         });

  PhType<PhObject>("PhObject")
      .constructor<>()
      .constructor<std::string>()
      .property("id", &PhObject::getId, &PhObject::setId)
      .property_meta("editorVisible", false)
      .readonly_property("runtimeId", &PhObject::getRuntimeId)
      .property_meta("editorVisible", false)
      .property("name", &PhObject::getName, &PhObject::setName)
      .signal<PhPropertyChangeEvent>("propertyChanged",
                                     &PhObject::onPropertyChanged,
                                     &PhObject::disconnectPropertyChanged);
}
