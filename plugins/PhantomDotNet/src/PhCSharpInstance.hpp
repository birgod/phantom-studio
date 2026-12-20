#pragma once

#include <scripting/PhScriptClass.hpp>
#include <scripting/PhScriptInstance.hpp>

#include <cstdint>
#include <string>
#include <vector>

class PhObject;

// A live C# object bound to its native host.
//
// Holds an opaque handle rather than a pointer to the managed object: a
// collectible load context will not unload while a native strong reference into
// it exists, and dropping every instance is precisely what a reload does.
class PhCSharpInstance : public PhScriptInstance {
public:
  // `host` carries the instance, and outlives it.
  PhCSharpInstance(int64_t handle, const PhObject *host,
                   PhScriptClass description);
  ~PhCSharpInstance() override;

  PhCSharpInstance(const PhCSharpInstance &) = delete;
  PhCSharpInstance &operator=(const PhCSharpInstance &) = delete;

  int64_t handle() const { return _handle; }

  bool hasMember(std::string_view name) const override;
  PhVariant get(std::string_view name) const override;
  bool set(std::string_view name, const PhVariant &value) override;
  PhVariant call(std::string_view name,
                 std::span<const PhVariant> args) override;

  std::vector<StateEntry> captureState() const override;
  void restoreState(std::span<const StateEntry> state) override;

private:
  int64_t _handle = 0;
  const PhObject *_host = nullptr;
  // The class as described at load time; its exported properties are what
  // captureState carries across a reload.
  PhScriptClass _description;
};
