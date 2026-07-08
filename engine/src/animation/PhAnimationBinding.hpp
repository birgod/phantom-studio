#pragma once

#include "PhApi.hpp"
#include "PhRef.hpp"
#include <string>

class PhObject;
class PhScene;

// Binds one animation track to a concrete scene object by id. The binding lives
// on the player (scene side), never in the clip, so a clip stays object-
// agnostic and reusable. Resolution is lazy and weak: a deleted target simply
// becomes invalid and its track is skipped.
class PH_API PhAnimationBinding {
public:
  PhAnimationBinding() = default;
  explicit PhAnimationBinding(std::string objectId)
      : _objectId(std::move(objectId)) {}

  const std::string &objectId() const { return _objectId; }
  void setObjectId(std::string id);

  // Resolve _objectId against the scene once; keeps a weak handle so a later
  // deletion is observed. No-op when already resolved to a live object.
  void resolve(PhScene *scene);
  void invalidate() { _resolved.reset(); }

  bool valid() const { return _resolved.isValid(); }
  PhObject *object() const { return _resolved.get(); }

private:
  std::string _objectId;
  PhWeakRef<PhObject> _resolved; // runtime cache, not serialized
};
