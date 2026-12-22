#pragma once

#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhResource;

// Calls a method of an object -- of this graph, of any open scene -- or of an
// asset, when triggered: a rig takes its pictures, a tracker learns its
// background, a script's own method runs. Set Property is for a value.
//
// Each of the method's parameters is an input, wired or set on the node; one
// with nothing takes the method's default. An object or an asset is given by
// its id, as the Asset node gives it. `result` is what the method returned, an
// object by its id.
//
// The method runs where its object lives: at once in this graph, on its
// scene's thread in a scene, on the main thread for an asset, as its button in
// the panel does. So the answer may come a few steps later; `waiting` says how
// many are out, and each comes with a `done` or a `failed` of its own, in the
// order they were asked for. One that takes long holds up that scene, or the
// main thread, meanwhile.
//
// What the engine calls itself (PhMeta::Internal, a node's onStart) is refused.
class PH_API PhCallMethodNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCallMethodNode();
  ~PhCallMethodNode() override;

  const std::string &targetId() const;
  void setTargetId(const std::string &id);
  // Called instead of the object when there is one.
  PhRef<PhResource> asset() const;
  void setAsset(PhRef<PhResource> asset);
  const std::string &method() const;
  void setMethod(const std::string &name);

  // The target's methods, one per line.
  std::string methodOptions() const;

  void process() override;
  bool needsGraphTick() const override;
  std::string failureMessage() const override;

protected:
  void onStart() override;
  void onStop() override;

private:
  // The type of what it calls, or null while that is not open.
  PhTypeInfo *targetType() const;
  // The method's parameters as inputs, in their order. Those it does not have
  // go, unless `onlyAdd`.
  void syncArguments(bool onlyAdd = false);
  void call();
};
