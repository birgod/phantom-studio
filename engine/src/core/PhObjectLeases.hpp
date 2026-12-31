#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <vector>

class PhObject;
class PhSharedObject;

// A lease (PhLease) of every shared object an object refers to, held while the
// object is active.
//
// Nobody writing a component or a resource manages uses. Every writable
// property that holds a resource -- a PhRef<T>, or a container of them
// (PhPropertyInfo::elementRefType) -- has it leased while its owner is active,
// unless the property says PhMeta::NoLease. Script classes are covered the same
// way: their exported references are reflected properties too.
//
// The owner's base class drives it, so its own hooks see the resources ready:
//
//   node           active while loaded   leased before onLoad,
//                                         released after onUnload
//   resource       active while enabled  leased before onEnable,
//                                         released after onDisable
//
// A change to such a property while active moves the lease. The new resource
// is up before the old one is let go, so swapping to the same one, or to one
// that shares its data, never unloads anything.
//
// Changes are seen through the owner's property-changed signal: a setter that
// does not notify is not followed until the owner is next activated. A change
// that names no property (a script reload) re-reads every one. An owner with no
// such property and no script is not listened to: it may move in every step.
//
// Owned by the owner and used on the thread that owns it.
class PH_API PhObjectLeases {
public:
  explicit PhObjectLeases(PhObject &owner);
  ~PhObjectLeases();

  PhObjectLeases(const PhObjectLeases &) = delete;
  PhObjectLeases &operator=(const PhObjectLeases &) = delete;

  void setActive(bool active);
  bool isActive() const;
  // The owner has a script now, whose class may have such properties.
  void onScriptGiven();

  // What is leased now, one entry per lease.
  std::vector<std::shared_ptr<PhSharedObject>> leased() const;

private:
  struct Impl;
  std::shared_ptr<Impl> _impl;
};
