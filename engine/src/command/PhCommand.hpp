#pragma once

#include <string>

class PhCommand {
public:
  virtual ~PhCommand() = default;
  virtual void execute() = 0;
  virtual void undo() = 0;
  virtual std::string getName() const = 0;

  virtual bool canMerge(const PhCommand *) const { return false; }
  virtual void mergeWith(PhCommand *) {}
};
