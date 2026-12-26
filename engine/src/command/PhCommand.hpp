#pragma once

#include <functional>
#include <string>

class PhObject;
class PhVariant;

class PhCommand {
public:
  virtual ~PhCommand() = default;
  virtual void execute() = 0;
  virtual void undo() = 0;
  virtual std::string name() const = 0;

  // Why it cannot do its work now, asked before it runs; empty when it can.
  // One that cannot is not run and leaves no step to undo, and whoever asked
  // for it is told why -- not a success that changed nothing.
  virtual std::string whyNot() const { return {}; }

  // The properties it sets by themselves, each with what was seen in it before,
  // and what the object's own was: another while a clip is looked at
  // (PhPreviewValues). None for a command that does something else, or more
  // than that.
  using EditVisitor =
      std::function<void(PhObject &object, const std::string &property,
                         const PhVariant &before, const PhVariant &own)>;
  virtual void forEachEdit(const EditVisitor &) const {}

  virtual bool canMerge(const PhCommand *) const { return false; }
  virtual void mergeWith(PhCommand *) {}
};
