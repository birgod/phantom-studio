#pragma once

#include <scripting/PhScriptClass.hpp>
#include <scripting/PhScriptInstance.hpp>
#include "PhRustLibrary.hpp"

#include <memory>

// A live object of a Rust script class.
//
// Holds the library it was built from, not just a handle into it. The engine
// drops instances of the previous generation when a build replaces them, and
// until it has, an instance must still be able to answer -- so the library it
// belongs to has to outlive it, whichever generation is current.
class PhRustInstance : public PhScriptInstance {
public:
  PhRustInstance(std::shared_ptr<PhRustLibrary> library, uint64_t handle,
                 PhScriptClass description);
  ~PhRustInstance() override;

  bool hasMember(std::string_view name) const override;
  PhVariant get(std::string_view name) const override;
  bool set(std::string_view name, const PhVariant &value) override;
  PhVariant call(std::string_view name,
                 std::span<const PhVariant> args) override;

  std::vector<StateEntry> captureState() const override;
  void restoreState(std::span<const StateEntry> state) override;

private:
  std::shared_ptr<PhRustLibrary> _library;
  uint64_t _handle = 0;
  // What the class declared, so captureState knows which members are the
  // object's own state. Asking the library would answer for the class as it is
  // now, which during a reload is not the class this instance was built from.
  PhScriptClass _description;
};
