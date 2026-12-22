#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class PhObject;
class PhTypeInfo;
class PhVariant;
class PhPropertyInfo;

// Resolves object references (resource handles, prefab links) to/from stable
// id strings. References (PhPropertyInfo::refType) are never inlined; they
// store only an id and are reconnected through this resolver on load. The
// reflection layer stays decoupled: callers (e.g. the scene archive) supply the
// resolver backed by the resource/asset servers.
struct PH_API PhArchiveRefResolver {
  std::function<std::string(const PhVariant &)> idOf;
  std::function<PhVariant(const std::string &, PhTypeInfo *)> resolve;
  // Called when resolve() finds nothing during load: the target object may not
  // exist yet (a root component referencing a deep descendant loaded later).
  // The reference is recorded and retried by runDeferred() once the whole graph
  // is built. When unset, an unresolved reference is simply left empty. Either
  // way `owner`, the object `obj` is, keeps the id (PhAbsentValues)
  // until it is resolved; null when `obj` is no PhObject.
  std::function<void(PhObject *owner, void *obj, PhPropertyInfo *prop,
                     const std::string &id, PhTypeInfo *type)>
      deferReference;
  std::shared_ptr<std::vector<std::function<void()>>> deferredFixups;
  void runDeferred() const {
    if (!deferredFixups)
      return;
    for (auto &fixup : *deferredFixups)
      fixup();
    deferredFixups->clear();
  }
  explicit operator bool() const { return idOf && resolve; }
};

// Live references seen while saving, keyed by the id written to the archive.
// Id lookup through the resource/asset servers only reaches published objects;
// a scene can also hold resources that exist solely in memory (an importer's
// generated meshes and materials, for instance). Round-tripping those in
// process requires remembering the instances, not just their ids.
using PhArchiveRefTable = std::unordered_map<std::string, PhVariant>;

// Bridge between reflected objects and the format-neutral PhArchive tree.
// All type-specific data flows through reflection — there is no per-type code.
class PH_API PhReflectionArchive {
public:
  // Serialize a reflected object's properties (incl. base classes) into an
  // archive object node carrying "__type".
  static PhArchive save(void *obj, PhTypeInfo *typeInfo,
                        const PhArchiveRefResolver *refs = nullptr);

  // Apply an archive node onto an existing object.
  static bool load(void *obj, PhTypeInfo *typeInfo, const PhArchive &node,
                   const PhArchiveRefResolver *refs = nullptr);

  // Instantiate from node["__type"] via the type registry, then load into it.
  // Returns an object (shared) PhVariant, or an invalid variant on failure.
  static PhVariant create(const PhArchive &node,
                          const PhArchiveRefResolver *refs = nullptr);

  // What the object, and the ones it owns, keep because nothing could make or
  // find it as they were read (PhAbsentValues), made or found now where
  // that has become possible: a plugin was turned on. A property given another
  // value since keeps that one. How many were set.
  static size_t reviveAbsentValues(PhObject &object,
                                   const PhArchiveRefResolver *refs = nullptr);
  // Whether there is any such value to be set.
  static bool keepsAbsentValues(PhObject &object);

  // Value-equality for property values: scalars compare directly, reflected
  // class types (vectors, colors, ...) compare via their serialization. Used to
  // suppress commands for no-op edits.
  static bool valueEquals(const PhVariant &a, const PhVariant &b);
};
