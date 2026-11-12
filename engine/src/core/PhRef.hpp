#pragma once

#include <atomic>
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
// Borrowing for a call:     T* / T& parameters. Not stored.
//
// A resource held in a writable PhRef property (or a list of them) is also
// *used*: enabled while its owner is loaded or enabled, by the owner's base
// class (PhResourceUses). Nothing to write for it; a reference that only names
// its resource says PhMeta::NoClaim.
//
// A reflected property refers to a PhObject only through PhRef. PhType refuses
// a writable T*, and a std::shared_ptr or std::weak_ptr to one: those would be
// saved by inlining the object, or not at all.
//
// Not a pointer despite living nearby: PhResourceClaim (an enable claim held by
// something that is not a property).
//
// A reference does not make an object safe to use from another thread than the
// one that owns it: it says where the object is, and the owner may destroy it
// right after. Resolve and use one on the thread that owns the object.

class PhObject;

// PhObject, spelled so that naming it depends on T: a PhRef member that
// touches the object is checked when it is instantiated, where PhObject is
// complete, not where this header declares it.
template <typename> struct PhRefObject {
  using type = PhObject;
};

// What a PhRef watches an object by. The object keeps it and every reference
// shares it, so it outlives the object and can be read without touching it.
struct PhObjectCell {
  // Where the object is now: moved along with it, null once it is gone.
  std::atomic<PhObject *> where{nullptr};
  // Whose thread it is touched on (PhObject::getAffinity): the scene it belongs
  // to, or null.
  std::atomic<const void *> affinity{nullptr};
};

// A reference to a PhObject, saved by its id.
//
// Given shared ownership of an object that references keep alive (a resource),
// it holds that ownership. Otherwise it watches: a node is owned by its scene,
// and a reference must neither keep a deleted node around nor dangle once it
// goes. A raw pointer is always watched -- it carries no ownership to share --
// so a resource is assigned as the std::shared_ptr it is handed out as.
//
// Watching goes through the object's own cell (PhObject keeps it): where the
// object is now, moved along when it is moved, null once it is gone or its
// references were cut (PhObject::invalidateRefs). Only the object writes it.
//
// Its layout does not depend on T, so a header may hold one to a type it only
// declares.
template <typename T> class PhRef {
  template <typename> friend class PhRef;
  using Cell = std::shared_ptr<const PhObjectCell>;

  std::shared_ptr<T> _held;
  Cell _cell;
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
      : _held(other._held), _cell(other._cell), _id(other._id) {}

  PhRef &operator=(T *object) {
    reset();
    if (object) {
      const typename PhRefObject<T>::type *base = object;
      // A moved-from object has neither a place nor an id.
      if ((_cell = base->_selfCell()))
        _id = base->getId();
    }
    return *this;
  }

  template <typename U>
    requires std::convertible_to<U *, T *>
  PhRef &operator=(std::shared_ptr<U> object) {
    *this = static_cast<T *>(object.get());
    if (object && object->isHeldByReferences())
      _held = std::move(object);
    return *this;
  }

  T *get() const {
    if (_held)
      return _held.get();
    return _cell
               ? static_cast<T *>(_cell->where.load(std::memory_order_acquire))
               : nullptr;
  }
  T *operator->() const { return get(); }
  T &operator*() const { return *get(); }
  // Answered without T: a header may ask about a type it only declares.
  bool isValid() const {
    return _held || (_cell && _cell->where.load(std::memory_order_acquire));
  }
  explicit operator bool() const { return isValid(); }

  // The ownership this reference holds: the asset, or null for an object it
  // only watches.
  std::shared_ptr<T> shared() const { return _held; }
  // The id it was given, also once a watched object is gone.
  const std::string &getId() const { return _id; }
  // Whose thread the object is touched on, read without touching it: what
  // lets a call be sent there while the object may be going on that thread.
  const void *getAffinity() const {
    return _cell ? _cell->affinity.load(std::memory_order_acquire) : nullptr;
  }

  void reset() {
    _held.reset();
    _cell.reset();
    _id.clear();
  }
};
