#pragma once

#include "PhLink.hpp"
#include <memory>
#include <string>

// Which pointer to hold
// ---------------------
//
// Owning:                   std::unique_ptr / std::shared_ptr. Never wrapped.
// Watching a PhObject       PhWeakRef<T>. Reads null once the object is gone,
//   owned elsewhere:        whoever owns it and however.
// A saved reference to a    PhRef<T>. A PhWeakRef plus the object's id, which
//   scene object:           is what serialization writes.
// A saved reference to an   PhSharedRef<T>. Keeps the asset alive like a
//   asset (resource):       shared_ptr, and is what tells reflection that the
//                           property is a reference (RefType: saved by id,
//                           picked from the asset browser) rather than an
//                           object it owns.
// Borrowing for a call:     T* / T& parameters. Not stored.
//
// A resource held in a writable PhSharedRef property (or a list of them) is
// also *used*: enabled while its owner is loaded or enabled, by the owner's
// base class (PhResourceUses). Nothing to write for it; a reference that only
// names its resource says PhMeta::NoClaim.
//
// A reflected property refers to a PhObject only through PhRef / PhSharedRef.
// PhType refuses a writable T*, a std::shared_ptr or std::weak_ptr to one, and
// any PhWeakRef: those would be saved by inlining the object, or not at all.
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

  T *get() const { return static_cast<T *>(_link.get()); }

  bool isValid() const { return get() != nullptr; }
  explicit operator bool() const { return isValid(); }
  T *operator->() const { return get(); }
  void reset() { _link = nullptr; }
};

template <typename T> class PhRef {
  std::string _id;
  PhWeakRef<T> _weak;

public:
  using element_type = T;

  PhRef() = default;

  explicit PhRef(T *obj) { *this = obj; }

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
  T &operator*() const { return *_ptr; }
  explicit operator bool() const { return _ptr != nullptr; }
  bool isValid() const { return _ptr != nullptr; }
  void reset() { _ptr.reset(); }
};
