#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// A live object of a script class, bound to the native host that carries it.
// Godot calls this a ScriptInstance; the engine holds one per scripted host and
// routes every reflected access through it.
//
// The host outlives the instance: a reload throws the instance away, keeps the
// host, and builds a new one, which is what makes state transfer possible.
class PH_API PhScriptInstance {
public:
  using StateEntry = std::pair<std::string, PhVariant>;

  virtual ~PhScriptInstance() = default;

  virtual bool hasMember(std::string_view name) const = 0;
  virtual PhVariant get(std::string_view name) const = 0;
  virtual bool set(std::string_view name, const PhVariant &value) = 0;
  // Missing methods are not an error: lifecycle hooks are all optional, and the
  // host asks for them by name every time.
  virtual PhVariant call(std::string_view name,
                         std::span<const PhVariant> args) = 0;

  // Exported state, for carrying values across a hot reload.
  virtual std::vector<StateEntry> captureState() const = 0;
  virtual void restoreState(std::span<const StateEntry> state) = 0;
};
