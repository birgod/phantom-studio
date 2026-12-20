#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

class PhObject;
class PhTypeInfo;
class PhVariant;

// What a script is told when it reaches an object that is gone.
class PH_API PhObjectGoneError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

// An object as a script binding keeps it between calls.
//
// A script keeps what it is handed for as long as it likes -- in a field, past
// the frame it was handed in -- while a node or a component belongs to its
// scene, which may delete it at any time. So a binding never keeps the bare
// pointer. It keeps one of these, and every use asks whether the object is
// still there: gone, the script is told what was there (Unity's destroyed
// object, Godot's previously freed instance) instead of reaching freed memory.
//
// An engine object is only watched -- a resource too: a handle may be let go of
// on any thread (a garbage collector's), and the last reference to a resource
// is not to be dropped there. A value (a Vector3f) that came with ownership,
// and anything the script built itself, is owned. A value lent for a call is
// only borrowed.
class PH_API PhScriptHandle {
public:
  // What a value read from the engine becomes in a script's hands. Null for a
  // value that is not an object.
  static std::shared_ptr<PhScriptHandle> of(const PhVariant &value);
  // An object the script built itself: nothing else holds it.
  static std::shared_ptr<PhScriptHandle> owning(std::shared_ptr<void> instance,
                                                const PhTypeInfo *type);
  // An engine object a script is attached to.
  static std::shared_ptr<PhScriptHandle> watching(PhObject *object);

  // The other way: an engine object as a value the engine takes. Under its
  // native class -- what its script makes of it has no typeid of its own, and a
  // variant carrying the shared one names no type.
  static PhVariant valueOf(PhObject *object);

  PhScriptHandle(void *instance, const PhTypeInfo *type,
                 std::shared_ptr<void> owned = {});

  // Where the instance is, as the type it was handed over as; null once an
  // engine object is gone.
  void *get() const;
  // The same, or PhObjectGoneError saying what was there.
  void *resolve() const;
  // The engine object behind it; null once gone, and for a value.
  PhObject *object() const;
  // The reference it watches the object by: what carries a call to the
  // object's thread without touching the object (phRunWhereOwned).
  const PhRef<PhObject> &reference() const { return _watch; }
  bool isAlive() const { return get() != nullptr; }
  // An engine object rather than a value.
  bool isObject() const { return _watched; }
  const PhTypeInfo *type() const { return _type; }
  // The ownership it holds, aliased to the instance; null when it holds none.
  std::shared_ptr<void> shared() const;
  // What it is: its type and id. Also once it is gone.
  const std::string &description() const { return _description; }

private:
  void *_instance = nullptr;
  const PhTypeInfo *_type = nullptr;
  std::shared_ptr<void> _owned;
  PhRef<PhObject> _watch;
  bool _watched = false;
  std::string _description;
};
