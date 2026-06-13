#pragma once

#include <memory>

// Internal holder for a resource reference owned by a component or material.
//
// The reference always keeps the resource alive (shared_ptr). The enable claim
// (onEnable/onDisable -> GPU residency) is held only while the owner is active,
// i.e. between setActive(true) and setActive(false). This is the single place
// that touches the resource enable refcount, so accounting stays balanced:
// one live active holder == exactly one enable claim. Move-only; a claim is
// never duplicated by a copy.
template <typename T> class PhActiveResource {
  std::shared_ptr<T> _ptr;
  bool _active = false;

public:
  PhActiveResource() = default;
  explicit PhActiveResource(std::shared_ptr<T> ptr) : _ptr(std::move(ptr)) {}

  ~PhActiveResource() {
    if (_active && _ptr)
      _ptr->disabled();
  }

  PhActiveResource(const PhActiveResource &) = delete;
  PhActiveResource &operator=(const PhActiveResource &) = delete;

  PhActiveResource(PhActiveResource &&o) noexcept
      : _ptr(std::move(o._ptr)), _active(o._active) {
    o._ptr = nullptr;
    o._active = false;
  }
  PhActiveResource &operator=(PhActiveResource &&o) noexcept {
    if (this != &o) {
      if (_active && _ptr)
        _ptr->disabled();
      _ptr = std::move(o._ptr);
      _active = o._active;
      o._ptr = nullptr;
      o._active = false;
    }
    return *this;
  }

  // Swap the referenced resource, transferring the active claim if held.
  void set(std::shared_ptr<T> ptr) {
    if (_ptr == ptr)
      return;
    if (_active && _ptr)
      _ptr->disabled();
    _ptr = std::move(ptr);
    if (_active && _ptr)
      _ptr->enabled();
  }

  // Acquire/release the enable claim following the owner's active state.
  void setActive(bool active) {
    if (_active == active)
      return;
    _active = active;
    if (_ptr)
      active ? _ptr->enabled() : _ptr->disabled();
  }

  bool isActive() const { return _active; }
  T *get() const { return _ptr.get(); }
  const std::shared_ptr<T> &shared() const { return _ptr; }
  T *operator->() const { return _ptr.get(); }
  T &operator*() const { return *_ptr; }
  explicit operator bool() const { return _ptr != nullptr; }
};
