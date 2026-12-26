#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string_view>

class PhCommand;
class PhObject;

// Has something to add to what is done: PhCommandServer asks it after each new
// step, and what it answers belongs to that step -- one undo takes both back.
// Not after an undo or a redo, which replay both.
//
// It is asked on the thread the step was made on, that of the scene it edits,
// and must not call the server, which waits for the answer.
class PH_API PhCommandFollower {
public:
  virtual ~PhCommandFollower() = default;

  // Whether an edit of that property would have something added to it.
  virtual bool follows(PhObject &object, std::string_view property) = 0;
  // What is to be run after `done`, which was; null for nothing.
  virtual std::unique_ptr<PhCommand> after(const PhCommand &done) = 0;
};
