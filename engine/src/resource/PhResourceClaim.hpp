#pragma once

#include <memory>

// A resource held by something that is not a reflected property, and the
// enable claim that use puts on it: a player opening its clip, a scan holding
// its camera for as long as it runs, the editor's live preview. A property
// needs none of this -- the owner's base class claims what its reference
// properties hold (PhResourceUses). Not one of the reference types in
// PhRef.hpp: what it adds is the claim, not a way of pointing.
//
// It always keeps the resource alive (shared_ptr). The enable claim
// (onEnable/onDisable -> GPU residency) is held only while the owner is active,
// i.e. between setActive(true) and setActive(false). This is the single place
// that touches the resource enable refcount, so accounting stays balanced:
// one live active holder == exactly one enable claim. Move-only; a claim is
// never duplicated by a copy.
template <typename T> class PhResourceClaim {
  std::shared_ptr<T> _ptr;
  bool _active = false;

public:
  PhResourceClaim() = default;
  explicit PhResourceClaim(std::shared_ptr<T> ptr) : _ptr(std::move(ptr)) {}

  ~PhResourceClaim() {
    if (_active && _ptr)
      _ptr->disable();
  }

  PhResourceClaim(const PhResourceClaim &) = delete;
  PhResourceClaim &operator=(const PhResourceClaim &) = delete;

  PhResourceClaim(PhResourceClaim &&o) noexcept
      : _ptr(std::move(o._ptr)), _active(o._active) {
    o._ptr = nullptr;
    o._active = false;
  }
  PhResourceClaim &operator=(PhResourceClaim &&o) noexcept {
    if (this != &o) {
      if (_active && _ptr)
        _ptr->disable();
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
      _ptr->disable();
    _ptr = std::move(ptr);
    if (_active && _ptr)
      _ptr->enable();
  }

  // Acquire/release the enable claim following the owner's active state.
  void setActive(bool active) {
    if (_active == active)
      return;
    _active = active;
    if (_ptr)
      active ? _ptr->enable() : _ptr->disable();
  }

  bool isActive() const { return _active; }
  T *get() const { return _ptr.get(); }
  const std::shared_ptr<T> &shared() const { return _ptr; }
  T *operator->() const { return _ptr.get(); }
  T &operator*() const { return *_ptr; }
  explicit operator bool() const { return _ptr != nullptr; }
};
