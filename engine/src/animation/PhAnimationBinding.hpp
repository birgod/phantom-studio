#pragma once

#include "PhApi.hpp"
#include "PhRef.hpp"
#include <string>

class PhObject;
class PhScene;
class PhVariant;

// Binds one animated property path to a concrete scene object by id. Bindings
// live on the player (scene side), never in the clip/sequence, so a source stays
// object-agnostic and reusable. Self-describing (carries its own path) so it
// works uniformly whether the source is a clip or a sequence. Resolution is lazy
// and weak: a deleted target becomes invalid and its samples are skipped.
class PH_API PhAnimationBinding {
public:
  PhAnimationBinding() = default;
  PhAnimationBinding(std::string path, std::string objectId)
      : _path(std::move(path)), _objectId(std::move(objectId)) {}

  const std::string &path() const { return _path; }
  void setPath(std::string path) { _path = std::move(path); }

  const std::string &objectId() const { return _objectId; }
  void setObjectId(std::string id);

  void resolve(PhScene *scene);
  void invalidate() { _resolved.reset(); }
  bool valid() const { return _resolved.isValid(); }
  PhObject *object() const { return _resolved.get(); }

  // Write a sampled value to the bound object's property (reflection, runtime
  // driven — no command). No-op when unresolved.
  void apply(const PhVariant &value) const;

private:
  std::string _path;
  std::string _objectId;
  PhWeakRef<PhObject> _resolved; // runtime cache, not serialized
};
