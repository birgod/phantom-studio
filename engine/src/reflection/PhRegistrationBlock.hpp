#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>

// One PH_REGISTRATION block, and whose it is.
//
// The application's own run as their module starts. A plugin's are kept for it
// instead, to be run when it is let in and taken back when it goes. They are
// kept because mapping a library is not a way to run them twice: a library
// with a vague-linkage static (STB_GNU_UNIQUE) stays in the process past its
// dlclose(), and mapped again its static initializers do not run.
class PH_API PhRegistrationBlock {
public:
  using Function = void (*)();

  explicit PhRegistrationBlock(Function function);
  // The module is really going: the block is code that will not be there.
  ~PhRegistrationBlock();

  PhRegistrationBlock(const PhRegistrationBlock &) = delete;
  PhRegistrationBlock &operator=(const PhRegistrationBlock &) = delete;

  // Blocks that arrive on this thread while the scope lives are `owner`'s:
  // open one around mapping its library.
  class PH_API Scope {
  public:
    explicit Scope(std::string owner);
    ~Scope();
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;

  private:
    std::string _owner;
    const std::string *_outer;
    uint64_t _firstArrival;
  };

  // Runs the owner's blocks that are not in force, in the order they arrived.
  // Empty when they are. Otherwise why not, and nothing of them stays: one
  // declares a type, or a name, that is another owner's already.
  [[nodiscard]] static std::string run(const std::string &owner);
  // Takes back everything they registered. The caller is responsible for there
  // being no live instances of the types and no held PhTypeInfo left.
  //
  // ⚠️ Not an optional tidy-up before unmapping a library: a PhTypeInfo is
  // little more than pointers into it, and the registry outlives it.
  //
  // ⚠️ The last one in goes first. What several owners name (a container of
  // an engine type) belongs to the first of them.
  static void withdraw(const std::string &owner);
  // Sets what they registered aside, or takes it up again: still registered,
  // and no longer offered (PhTypeRegistry::isOffered). For a plugin left
  // running that the project does not use. Withdrawing takes it up again.
  static void setAside(const std::string &owner, bool aside);

  // Whose block is running on this thread; empty for the application's.
  static const std::string &currentOwner();

private:
  bool _owned = false;
};
