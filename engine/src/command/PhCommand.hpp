#pragma once

#include <string>

class PhCommand {
public:
  virtual ~PhCommand() = default;
  virtual void execute() = 0;
  virtual void undo() = 0;
  virtual std::string getName() const = 0;

  // Why it cannot do its work now, asked before it runs; empty when it can.
  // One that cannot is not run and leaves no step to undo, and whoever asked
  // for it is told why -- not a success that changed nothing.
  virtual std::string whyNot() const { return {}; }

  virtual bool canMerge(const PhCommand *) const { return false; }
  virtual void mergeWith(PhCommand *) {}
};
