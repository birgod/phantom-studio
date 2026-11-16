#pragma once

#include "core/PhObject.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scripting/PhScriptHost.hpp"

#include <optional>
#include <span>
#include <string_view>

// Calling a script's override of an engine virtual.
//
// The engine's own virtual is the call site: it asks whether the object's
// script implements this hook and hands over if it does.
//
//     void PhComponent3d::onUpdate(double deltaTime) {
//       if (phCallScriptHook(this, "onUpdate", deltaTime))
//         return;
//       ...what the engine does when nothing overrides it...
//     }
//
// A trampoline class per scriptable type would be the other way to route this,
// and is what pybind11 makes you hand-write; it costs a generated class per
// type per hook and only ever works for objects created as that class. The
// branch costs one lookup, works on any object, and lets a script be attached
// to one that already exists.
//
// Which hooks exist is not decided here: a virtual becomes an extension point
// by being declared with `.virtual_method()`, and the call below is the other
// half of that declaration.
namespace PhScriptHook {

// Whether `object` is inside this hook already, so the engine implementation
// runs instead of the script's.
//
// This is what makes super() work. A script's `on_update` calling the base
// implementation re-enters the very virtual that dispatched to it; without a
// guard that is an infinite loop, and factoring every engine body out into a
// second function to avoid it would double the cost of every extension point.
PH_API bool isDispatching(const PhObject *object, std::string_view hook);

// Marks `object` as dispatching `hook` for its lifetime.
class PH_API Dispatching {
public:
  Dispatching(const PhObject *object, std::string_view hook);
  ~Dispatching();

  Dispatching(const Dispatching &) = delete;
  Dispatching &operator=(const Dispatching &) = delete;

private:
  const PhObject *_object;
  std::string_view _hook;
  bool _entered = false;

public:
  // False when the object was already inside this hook, which is a script
  // calling the base implementation: the caller runs its own body.
  bool entered() const { return _entered; }
};

PH_API PhVariant call(PhObject *object, std::string_view hook,
                      std::span<const PhVariant> args, bool &handled);

} // namespace PhScriptHook

// The form an engine virtual uses when it returns nothing.
//
// True means the script handled it and the caller returns; false means it did
// not, or that this is a super() call, and the engine's own body runs.
template <typename... Args>
bool phCallScriptHook(PhObject *object, std::string_view hook,
                      const Args &...args) {
  const PhVariant packed[] = {PhVariant(args)...};
  bool handled = false;
  PhScriptHook::call(object, hook, std::span<const PhVariant>(packed), handled);
  return handled;
}

inline bool phCallScriptHook(PhObject *object, std::string_view hook) {
  bool handled = false;
  PhScriptHook::call(object, hook, {}, handled);
  return handled;
}

// The form an engine virtual uses when it returns a value: nothing when the
// script did not answer, so the caller falls back to its own result.
template <typename Result>
std::optional<Result> phCallScriptHookFor(PhObject *object,
                                          std::string_view hook) {
  bool handled = false;
  PhVariant result = PhScriptHook::call(object, hook, {}, handled);
  if (!handled)
    return std::nullopt;
  return result.getValue<Result>();
}

template <typename Result, typename... Args>
std::optional<Result> phCallScriptHookFor(PhObject *object,
                                          std::string_view hook,
                                          const Args &...args) {
  const PhVariant packed[] = {PhVariant(args)...};
  bool handled = false;
  PhVariant result = PhScriptHook::call(
      object, hook, std::span<const PhVariant>(packed), handled);
  if (!handled)
    return std::nullopt;
  return result.getValue<Result>();
}
