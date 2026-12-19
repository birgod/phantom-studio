#pragma once

#include "core/PhSharedObject.hpp"

#include <memory>
#include <type_traits>
#include <utility>

// One use of a shared object (PhSharedObject), from when it is taken until it
// is let go: a player's clip while it plays, a scan's camera while it runs, the
// editor's live preview. It keeps the object alive too. There is no term: it
// lasts as long as the lease does.
//
// A property needs none of this -- its owner's base class leases what its
// references hold (PhObjectLeases). Nor does pointing at something: a PhRef
// uses nothing.
//
//     PhLease<PhSensorSourceResource> use;
//     use = PhLease(device);  // the new one is up before the old is let go
//     use.reset();
//
// Move-only: a use is never doubled by a copy.
template <typename T> class PhLease {
  std::shared_ptr<T> _object;

public:
  PhLease() = default;
  // Throws what beginUse() did, and then there is no use to let go.
  explicit PhLease(std::shared_ptr<T> object) {
    static_assert(std::is_base_of_v<PhSharedObject, T>,
                  "only a shared object (a resource) is leased");
    if (object)
      object->beginUse();
    _object = std::move(object);
  }
  // For an object using itself over a call made on it, which has no shared
  // pointer to itself. It has to outlive the lease.
  static PhLease borrow(T &object) {
    return PhLease(std::shared_ptr<T>(std::shared_ptr<void>(), &object));
  }
  ~PhLease() { reset(); }

  PhLease(const PhLease &) = delete;
  PhLease &operator=(const PhLease &) = delete;
  PhLease(PhLease &&other) noexcept : _object(std::move(other._object)) {}
  PhLease &operator=(PhLease &&other) noexcept {
    if (this != &other) {
      PhLease old(std::move(*this));
      _object = std::move(other._object);
    }
    return *this;
  }

  void reset() {
    // Emptied first: letting go may run code that comes back here.
    if (std::shared_ptr<T> object = std::move(_object))
      object->endUse();
  }

  T *get() const { return _object.get(); }
  const std::shared_ptr<T> &shared() const { return _object; }
  T *operator->() const { return _object.get(); }
  T &operator*() const { return *_object; }
  explicit operator bool() const { return _object != nullptr; }
};
