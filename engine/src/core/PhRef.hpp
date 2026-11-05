#pragma once

#include "PhLink.hpp"
#include <concepts>
#include <cstddef>
#include <memory>
#include <string>

// Which pointer to hold
// ---------------------
//
// Owning:                   std::unique_ptr / std::shared_ptr. Never wrapped.
// A reference to a          PhRef<T>. One spelling for a node, a component,
//   PhObject:               a graph node, a texture, a device. What it does is
//                           up to the object (PhObject::isHeldByReferences):
//                           an asset (a resource) is kept alive, anything else
//                           is watched and reads null once it is gone. Either
//                           way it is saved as the object's id and picked in
//                           the panel.
// Watching a PhObject,      PhWeakRef<T>. Reads null once the object is gone.
//   not saved:              Runtime only; never a property.
// Borrowing for a call:     T* / T& parameters. Not stored.
//
// A resource held in a writable PhRef property (or a list of them) is also
// *used*: enabled while its owner is loaded or enabled, by the owner's base
// class (PhResourceUses). Nothing to write for it; a reference that only names
// its resource says PhMeta::NoClaim.
//
// A reflected property refers to a PhObject only through PhRef. PhType refuses
// a writable T*, a std::shared_ptr or std::weak_ptr to one, and any PhWeakRef:
// those would be saved by inlining the object, or not at all.
//
// Not pointers despite living nearby: PhResourceClaim (an enable claim held by
// something that is not a property) and PhLink (the cuttable link the weak
// references are built on).
//
// None of these make an object safe to use from another thread than the one
// that owns it; see PhLink.

class PhObject;

template <typename T> class PhWeakRef {
  PhLink<PhObject> _link;

public:
  using element_type = T;

  PhWeakRef() = default;
  explicit PhWeakRef(PhLink<PhObject> link) : _link(std::move(link)) {}
  template <typename U>
    requires std::convertible_to<U *, T *>
  PhWeakRef(const PhWeakRef<U> &other) : _link(other.link()) {}

  const PhLink<PhObject> &link() const { return _link; }

  T *get() const { return static_cast<T *>(_link.get()); }

  bool isValid() const { return get() != nullptr; }
  explicit operator bool() const { return isValid(); }
  T *operator->() const { return get(); }
  void reset() { _link = nullptr; }
};

// A reference to a PhObject, saved by its id.
//
// Given shared ownership of an object that references keep alive (a resource),
// it holds that ownership. Otherwise it watches: a node is owned by its scene,
// and a reference must neither keep a deleted node around nor dangle once it
// goes. A raw pointer is always watched -- it carries no ownership to share --
// so a resource is assigned as the std::shared_ptr it is handed out as.
//
// Its layout does not depend on T, so a header may hold one to a type it only
// declares.
template <typename T> class PhRef {
  std::shared_ptr<T> _held;
  PhWeakRef<T> _watched;
  std::string _id;

public:
  using element_type = T;

  PhRef() = default;
  PhRef(std::nullptr_t) {}
  explicit PhRef(T *object) { *this = object; }
  template <typename U>
    requires std::convertible_to<U *, T *>
  PhRef(std::shared_ptr<U> object) {
    *this = std::move(object);
  }
  template <typename U>
    requires std::convertible_to<U *, T *>
  PhRef(const PhRef<U> &other)
      : _held(other.shared()), _watched(other.watched()), _id(other.getId()) {}

  PhRef &operator=(T *object) {
    reset();
    if (object) {
      _id = object->getId();
      _watched = object->template makeWeakRef<T>();
    }
    return *this;
  }

  template <typename U>
    requires std::convertible_to<U *, T *>
  PhRef &operator=(std::shared_ptr<U> object) {
    if (!object || !object->isHeldByReferences())
      return *this = static_cast<T *>(object.get());
    reset();
    _id = object->getId();
    _watched = object->template makeWeakRef<T>();
    _held = std::move(object);
    return *this;
  }

  T *get() const { return _held ? _held.get() : _watched.get(); }
  T *operator->() const { return get(); }
  T &operator*() const { return *get(); }
  // Answered without T: a header may ask about a type it only declares.
  bool isValid() const { return _held || _watched.link().get(); }
  explicit operator bool() const { return isValid(); }

  // The ownership this reference holds: the asset, or null for an object it
  // only watches.
  std::shared_ptr<T> shared() const { return _held; }
  const PhWeakRef<T> &watched() const { return _watched; }
  // The id it was given, also once a watched object is gone.
  const std::string &getId() const { return _id; }

  void reset() {
    _held.reset();
    _watched.reset();
    _id.clear();
  }
};
