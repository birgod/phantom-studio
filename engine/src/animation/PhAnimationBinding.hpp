#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>

class PhObject;
class PhScene;
class PhVariablesResource;
class PhVariant;

// Finds the node a path names relative to whoever plays the animation (child
// names joined by '/'); null when there is none.
using PhAnimationNodeFinder = std::function<PhObject *(const std::string &)>;

// One animated property, and the object of a scene that has it. Bindings are
// the player's, never in the clip or the timeline. Resolution is lazy and weak:
// a deleted target becomes invalid and its samples are skipped.
//
// The object is one of two. A clip's path names it, relative to the host that
// plays the clip, before a colon -- "Armature/Hips:rotation" (Godot's NodePath)
// -- and the host finds it, which is what lets one clip play on every copy of a
// model. With nothing before the property it is the host itself, and
// "Body#MorphTargetsComponent3d" is that node's component of that type
// (PhAnimationHost). A timeline names its objects by id instead, and an id,
// when set, wins.
//
// The property may name one entry of a map it holds, in brackets:
// "Body#MorphTargetsComponent3d:weights[Smile]" -- the rest of the map stays as
// it is. Of a property that is an object by name ("values[tint]", what a layer
// sets for its graph) a member is plain data: a number, or a list of them.
//
// An object id may be that of a Variables asset, which is opened for it:
// "current[brightness]" is one of its variables.
class PH_API PhAnimationBinding {
public:
  PhAnimationBinding() = default;
  PhAnimationBinding(std::string path, std::string objectId)
      : _path(std::move(path)), _objectId(std::move(objectId)) {}

  const std::string &path() const { return _path; }
  void setPath(std::string path) { _path = std::move(path); }

  const std::string &objectId() const { return _objectId; }
  void setObjectId(std::string id);

  // The node part of the path ("" when it names none), the property, and the
  // map entry it names ("" when none).
  std::string_view nodePath() const;
  std::string_view property() const;
  std::string_view key() const;

  void resolve(PhScene *scene, const PhAnimationNodeFinder &findNode = {});
  void invalidate() { _resolved.reset(); }
  bool valid() const { return _resolved.isValid(); }
  PhObject *object() const { return _resolved.get(); }

  // Write a sampled value to the bound object's property (reflection, runtime
  // driven — no command). No-op when unresolved.
  void apply(const PhVariant &value) const;
  // What the bound property (or the entry of it) is now; nothing when
  // unresolved.
  PhVariant read() const;

private:
  std::string _path;
  std::string _objectId;
  PhRef<PhObject> _resolved; // runtime cache, not serialized
  // Kept open while it is what is bound, and looked for no more than once.
  std::shared_ptr<PhVariablesResource> _variables;
  bool _lookedForAsset = false;
};
