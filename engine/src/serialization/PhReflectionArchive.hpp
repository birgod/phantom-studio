#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class PhTypeInfo;
class PhVariant;
class PhPropertyInfo;

// Resolves object references (resource handles, prefab links) to/from stable
// id strings. Properties tagged with "refType" metadata are never inlined;
// they store only an id and are reconnected through this resolver on load.
// The reflection layer stays decoupled: callers (e.g. the scene archive) supply
// the resolver backed by the resource/asset servers.
struct PH_API PhArchiveRefResolver {
  std::function<std::string(const PhVariant &)> idOf;
  std::function<PhVariant(const std::string &, PhTypeInfo *)> resolve;
  // Called when resolve() finds nothing during load: the target object may not
  // exist yet (a root component referencing a deep descendant loaded later).
  // The reference is recorded and retried by runDeferred() once the whole graph
  // is built. When unset, an unresolved reference is simply left empty as
  // before.
  std::function<void(void *obj, PhPropertyInfo *prop, const std::string &id,
                     PhTypeInfo *type)>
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

  // Value-equality for property values: scalars compare directly, reflected
  // class types (vectors, colors, ...) compare via their serialization. Used to
  // suppress commands for no-op edits.
  static bool valueEquals(const PhVariant &a, const PhVariant &b);
};
