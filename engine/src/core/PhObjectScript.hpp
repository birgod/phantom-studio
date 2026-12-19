#pragma once

#include "core/PhObject.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <array>
#include <optional>
#include <span>
#include <string_view>

class PhTypeInfo;
template <typename T> class PhType;

// The script an object runs, as the object and the engine's virtuals need it.
// What a source, a class and an instance are is the scripting layer's to know
// (PhScriptHost), and it is the one that puts a script on an object: nothing
// below it includes it.
class PH_API PhObjectScript {
public:
  virtual ~PhObjectScript();

  // The type the script makes of its object. Null while no class is bound.
  virtual PhTypeInfo *type() const = 0;

  // The object's life, as its node goes through it (PhNode). Loading binds the
  // class and runs nothing: an object being edited needs its type and its
  // exported members only. Starting is where the script first runs, and
  // stopping throws the instance away with whatever it did to the values it was
  // started from, which is what makes playing a scene non-destructive.
  virtual void load() = 0;
  virtual void start() = 0;
  virtual void stop() = 0;
  virtual void unload() = 0;

  // Binds again after the source changed. Starts nothing that was not running.
  // False when the class is unknown.
  virtual bool reload() = 0;

  // Runs the script's override of `hook`. Nothing when it has none, or when it
  // is the one calling: a script's super() re-enters the very virtual that
  // dispatched to it, and the engine's own body runs then.
  virtual std::optional<PhVariant>
  callHook(std::string_view hook, std::span<const PhVariant> args) = 0;
};

// Adds to PhObject's declaration what it says about its script. Called from
// there and defined by the scripting layer, whose types it names: a second
// declaration of PhObject would put these members before or after the others by
// link order, and a scene file lists them in that order.
void phDeclareScriptMembers(PhType<PhObject> &type);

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
// Which hooks exist is not decided here: a virtual becomes an extension point
// by being declared with `.virtual_method()`, and the call is the other half of
// that declaration.

// The form for a virtual that returns a value: nothing when the script did not
// answer, so the caller falls back to its own result.
template <typename Result, typename... Args>
std::optional<Result> phCallScriptHookFor(PhObject *object,
                                          std::string_view hook,
                                          const Args &...args) {
  PhObjectScript *script = object->script();
  if (!script)
    return std::nullopt;
  const std::array<PhVariant, sizeof...(Args)> packed{PhVariant(args)...};
  const std::optional<PhVariant> result = script->callHook(hook, packed);
  if (!result)
    return std::nullopt;
  return result->template getValue<Result>();
}

// The form for one that returns nothing: whether the script handled it.
template <typename... Args>
bool phCallScriptHook(PhObject *object, std::string_view hook,
                      const Args &...args) {
  PhObjectScript *script = object->script();
  if (!script)
    return false;
  const std::array<PhVariant, sizeof...(Args)> packed{PhVariant(args)...};
  return script->callHook(hook, packed).has_value();
}
