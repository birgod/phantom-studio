#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

class PhObject;

// A property of `target` was edited: a resource's users follow it, at the next
// safe point (PhResource::edited). Every edit through a command or an edit
// session says so, and so does every script binding's property write --
// a script's write is not undone with the person's, but it is not lost on
// the resource's users either.
PH_API void phPropertyEdited(PhObject *target);

// Generic reflection-driven property set command. Targets any reflected
// PhObject (node, component, scene, resource) by id and sets a property via
// reflection, capturing the previous value for undo.
//
// While a clip is looked at (PhAnimationPreview) the edit of what it moves is
// one of the object's own value, under the one shown.
class PH_API PhSetPropertyCommand : public PhCommand {
public:
  using ApplyCallback = std::function<void(PhObject *)>;

private:
  PhRef<PhObject> _targetRef;
  std::string _propertyName;
  PhVariant _oldValue;
  PhVariant _newValue;
  // The object's own, where another was shown when this was first executed.
  std::optional<PhVariant> _oldOwn;
  bool _wasExecuted = false;
  ApplyCallback _afterApply;
  uint64_t _mergeKey = 0;

public:
  // Captures the current value as the old value (inspector-style edit).
  PhSetPropertyCommand(PhObject *target, std::string propertyName,
                       PhVariant newValue, uint64_t mergeKey = 0,
                       ApplyCallback afterApply = {});

  // Explicit old/new values. Used when the value was already applied live
  // (e.g. a gizmo drag) and the command is built on commit.
  PhSetPropertyCommand(PhObject *target, std::string propertyName,
                       PhVariant oldValue, PhVariant newValue,
                       uint64_t mergeKey = 0, ApplyCallback afterApply = {});

  void execute() override;
  void undo() override;
  std::string name() const override { return "Set " + _propertyName; }
  void forEachEdit(const EditVisitor &visit) const override;

  bool canMerge(const PhCommand *other) const override;
  void mergeWith(PhCommand *other) override;

private:
  void applyValue(const PhVariant &value);
  const PhVariant &oldOwn() const { return _oldOwn ? *_oldOwn : _oldValue; }
};
