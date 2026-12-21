#pragma once

#include "reflection/PhApi.hpp"
#include "scripting/PhScriptClass.hpp"
#include "scripting/PhScriptInstance.hpp"
#include "scripting/PhScriptLibrary.hpp"

#include <memory>

class PhObject;

// A live object of a class in a PhScriptLibrary.
//
// Holds the library it was built from: until the engine drops the instances of
// a generation that was replaced, they still answer.
class PH_API PhScriptLibraryInstance : public PhScriptInstance {
public:
  // `host`: the object that runs it, which outlives it.
  PhScriptLibraryInstance(std::shared_ptr<PhScriptLibrary> library,
                          uint64_t handle, PhScriptClass description,
                          const PhObject *host);
  ~PhScriptLibraryInstance() override;

  bool hasMember(std::string_view name) const override;
  PhVariant get(std::string_view name) const override;
  bool set(std::string_view name, const PhVariant &value) override;
  PhVariant call(std::string_view name,
                 std::span<const PhVariant> args) override;

  std::vector<StateEntry> captureState() const override;
  void restoreState(std::span<const StateEntry> state) override;

private:
  // `value` for the library, which is given its own scripts for the objects
  // that run them.
  PhScriptValue given(const PhVariant &value) const;

  std::shared_ptr<PhScriptLibrary> _library;
  uint64_t _handle = 0;
  // The class as this instance was built from it, which during a reload is not
  // what its name means any more: captureState goes by it.
  PhScriptClass _description;
  const PhObject *_host = nullptr;
};
