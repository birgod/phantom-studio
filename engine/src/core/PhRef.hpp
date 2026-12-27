#pragma once

#include "reflection/PhApi.hpp"

#include <atomic>
#include <concepts>
#include <cstddef>
#include <forward_list>
#include <memory>
#include <string>
#include <utility>

// Which pointer to hold
// ---------------------
//
// Owning:                   std::unique_ptr / std::shared_ptr. Never wrapped.
// A reference to a          PhRef<T>. One spelling for a node, a component,
//   PhObject:               a graph node, a texture, a device. What it does is
//                           up to the object: a shared one (PhSharedObject: a
//                           resource) is kept alive, anything else is watched
//                           and reads null once it is gone. Either way it is
//                           saved as the object's id and picked in the panel.
// Using a shared object     PhLease<T>. A player's clip while it plays, a
//   for a while:            scan's camera while it runs. A PhRef points and
//                           keeps alive; only a lease makes it run.
// Borrowing for a call:     T* / T& parameters. Not stored.
//
// A resource in a writable PhRef property (or a list of them) is leased by the
// owner's base class while the owner is loaded or enabled (PhObjectLeases).
// Nothing to write for it; a reference that only names its resource says
// PhMeta::NoLease.
//
// A reflected property refers to a PhObject only through PhRef. PhType refuses
// a writable T*, and a std::shared_ptr or std::weak_ptr to one: those would be
// saved by inlining the object, or not at all.
//
// A reference does not make an object safe to use from another thread than the
// one that owns it: it says where the object is, and the owner may destroy it
// right after. Resolve and use one on the thread that owns the object.

class PhObject;

// Whether references keep the object alive (it is a PhSharedObject): a resource
// lives as long as one of its users does, while a node or a component belongs
// to one owner.
PH_API bool phIsShared(const PhObject &object);

// PhObject, spelled so that naming it depends on T: a PhRef member that
// touches the object is checked when it is instantiated, where PhObject is
// complete, not where this header declares it.
template <typename> struct PhRefObject {
  using type = PhObject;
};

// Who an object is, where it is and whose. The object keeps it and every
// reference shares it, so it outlives the object and can be read from any
// thread without touching it. Only the object writes it.
class PhObjectCell {
public:
  // The object, null once it is gone: or the one that was put in its place
  // (PhObject::takeRefsOf).
  std::atomic<PhObject *> where{nullptr};
  // Whose thread it is touched on (PhObject::affinity): the scene it belongs
  // to, or null.
  std::atomic<const void *> affinity{nullptr};

  explicit PhObjectCell(std::string id) { setId(std::move(id)); }

  // The object's id now, or the last it had. What was handed out stays valid
  // as long as the cell does, also when the id changes.
  const std::string &id() const { return *_id.load(std::memory_order_acquire); }
  // An object may get its id after something refers to it: a model's texture is
  // named once the model is published, a graph once its file is read.
  void setId(std::string id) {
    _ids.push_front(std::move(id));
    _id.store(&_ids.front(), std::memory_order_release);
  }

private:
  // Every id it has had, newest first: one, or rarely two.
  std::forward_list<std::string> _ids;
  std::atomic<const std::string *> _id{nullptr};
};

// A reference to a PhObject, saved by its id.
//
// Given shared ownership of a shared object (a resource), it holds that
// ownership. Otherwise it watches: a node is owned by its scene,
// and a reference must neither keep a deleted node around nor dangle once it
// goes. A raw pointer is always watched -- it carries no ownership to share --
// so a resource is assigned as the std::shared_ptr it is handed out as.
//
// Watching goes through the object's own cell (PhObject keeps it), null once it
// is gone or its references were cut (PhObject::invalidateRefs).
//
// Its layout does not depend on T, so a header may hold one to a type it only
// declares.
template <typename T> class PhRef;

namespace PhObjectRegistry {
PH_API PhRef<PhObject> find(const std::string &id);
}

template <typename T> class PhRef {
  template <typename> friend class PhRef;
  friend PhRef<PhObject> PhObjectRegistry::find(const std::string &id);
  using Cell = std::shared_ptr<const PhObjectCell>;

  std::shared_ptr<T> _held;
  Cell _cell;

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
  PhRef(const PhRef<U> &other) : _held(other._held), _cell(other._cell) {}

  PhRef &operator=(T *object) {
    reset();
    if (object) {
      const typename PhRefObject<T>::type *base = object;
      _cell = base->_selfCell();
    }
    return *this;
  }

  template <typename U>
    requires std::convertible_to<U *, T *>
  PhRef &operator=(std::shared_ptr<U> object) {
    *this = static_cast<T *>(object.get());
    if (object && phIsShared(*object))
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
  // The object's id, also once a watched object is gone; empty for none.
  const std::string &id() const {
    static const std::string none;
    return _cell ? _cell->id() : none;
  }
  // Whose thread the object is touched on, read without touching it: what
  // lets a call be sent there while the object may be going on that thread.
  const void *affinity() const {
    return _cell ? _cell->affinity.load(std::memory_order_acquire) : nullptr;
  }

  void reset() {
    _held.reset();
    _cell.reset();
  }
};
