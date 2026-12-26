#pragma once

#include "command/PhCommand.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

class PhObject;

// Sets a component's values to those of another instance of its type, as one
// step to undo: one set-property command per saved property that differs, the
// same command an edit in the panel makes. What the component is rather than
// what it holds -- id, name, enabled, locked, its script -- stays.
//
// The comparison is between saved forms (PhReflectionArchive), so it covers
// exactly what a scene file would: no per-type code, scripted classes too.
// A locked component (or one on a locked node) is left as it is.
class PH_API PhComponentValuesCommand : public PhCommand {
public:
  void execute() override;
  void undo() override;
  std::string name() const override { return _name; }
  void forEachEdit(const EditVisitor &visit) const override;

  // Whether anything differs. A command that changes nothing need not be run.
  bool changesAnything() const { return !_edits.empty(); }

  // Not copyable (it owns its edits). Said outright: an exported class has
  // every implicit member generated, and a copy of the edits does not compile.
  PhComponentValuesCommand(const PhComponentValuesCommand &) = delete;
  PhComponentValuesCommand &
  operator=(const PhComponentValuesCommand &) = delete;

protected:
  PhComponentValuesCommand(PhObject *target, std::string name);
  void takeValuesFrom(PhObject &source);

private:
  PhObject *_target = nullptr; // only while planning
  std::string _name;
  std::vector<std::unique_ptr<PhSetPropertyCommand>> _edits;
};

// Back to what a new component of its type starts with (Unity's Reset).
class PH_API PhResetComponentCommand : public PhComponentValuesCommand {
public:
  explicit PhResetComponentCommand(PhObject *component);
};

// To what a copy carries (phCopyComponent). Only a copy of the same type.
class PH_API PhPasteComponentValuesCommand : public PhComponentValuesCommand {
public:
  PhPasteComponentValuesCommand(PhObject *component, std::string copy);
};
