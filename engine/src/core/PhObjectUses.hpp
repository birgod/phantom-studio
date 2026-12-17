#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <vector>

class PhObject;

// The shared objects an object uses, in use while the object is active.
//
// Shared is held by references (PhObject::isHeldByReferences): resources.
// Nobody writing a component or a resource manages uses. Every writable
// property that holds one -- a PhRef<T>, or a container of them
// (PhMeta::RefElement) -- has it in use (PhObject::beginUse, which enables a
// resource) while its owner is active, unless the property says
// PhMeta::NoClaim. Script classes are covered the same way: their exported
// references are reflected properties too.
//
// The owner's base class drives it, so its own hooks see the resources ready:
//
//   node           active while loaded   claimed before onLoad,
//                                         released after onUnload
//   resource       active while enabled  claimed before onEnable,
//                                         released after onDisable
//
// A change to such a property while active moves the claim. The new resource
// is enabled before the old one is let go, so swapping to the same one, or to
// one that shares its data, never unloads anything.
//
// Changes are seen through the owner's property-changed signal: a setter that
// does not notify is not followed until the owner is next activated. A change
// that names no property (a script reload) re-reads every one.
//
// Owned by the owner and used on the thread that owns it, like the claims it
// replaces.
class PH_API PhObjectUses {
public:
  explicit PhObjectUses(PhObject &owner);
  ~PhObjectUses();

  PhObjectUses(const PhObjectUses &) = delete;
  PhObjectUses &operator=(const PhObjectUses &) = delete;

  void setActive(bool active);
  bool isActive() const;

  // What is claimed now, one entry per claim.
  std::vector<std::shared_ptr<PhObject>> claimed() const;

private:
  struct Impl;
  std::shared_ptr<Impl> _impl;
};
