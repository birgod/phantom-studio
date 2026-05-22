#pragma once

#include <atomic>
#include <memory>
#include <string>

class PhObject;

// Non-owning safe reference to a PhObject. get() returns nullptr after destroy.
template <typename T> class PhWeakRef {
  std::weak_ptr<std::atomic<PhObject *>> _ctrl;

public:
  using element_type = T;

  PhWeakRef() = default;
  explicit PhWeakRef(std::weak_ptr<std::atomic<PhObject *>> ctrl)
      : _ctrl(std::move(ctrl)) {}

  T *get() const {
    if (auto s = _ctrl.lock()) {
      return static_cast<T *>(s->load(std::memory_order_acquire));
    }
    return nullptr;
  }

  bool isValid() const { return get() != nullptr; }
  explicit operator bool() const { return isValid(); }
  T *operator->() const { return get(); }
  void reset() { _ctrl.reset(); }
};

// PhWeakRef + UUID for serialization.
template <typename T> class PhRef {
  std::string _id;
  PhWeakRef<T> _weak;

public:
  using element_type = T;

  PhRef() = default;

  PhRef(T *obj) { *this = obj; }

  PhRef &operator=(T *obj) {
    if (obj) {
      _id = obj->getId();
      _weak = obj->template makeWeakRef<T>();
    } else {
      reset();
    }
    return *this;
  }

  T *get() const { return _weak.get(); }
  T *operator->() const { return get(); }
  explicit operator bool() const { return _weak.isValid(); }
  bool isValid() const { return _weak.isValid(); }
  const std::string &getId() const { return _id; }
  void reset() {
    _id.clear();
    _weak.reset();
  }
};

// Shared ownership reference. Replaces PhResourceHandle.
template <typename T> class PhSharedRef {
  std::shared_ptr<T> _ptr;

public:
  using element_type = T;

  PhSharedRef() = default;
  PhSharedRef(std::shared_ptr<T> ptr) : _ptr(std::move(ptr)) {}

  PhSharedRef &operator=(std::shared_ptr<T> ptr) {
    _ptr = std::move(ptr);
    return *this;
  }

  T *get() const { return _ptr.get(); }
  std::shared_ptr<T> shared() const { return _ptr; }
  T *operator->() const { return _ptr.get(); }
  explicit operator bool() const { return _ptr != nullptr; }
  bool isValid() const { return _ptr != nullptr; }
  void reset() { _ptr.reset(); }
};
