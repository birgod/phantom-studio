#pragma once

#include "reflection/PhApi.hpp"
#include "scripting/PhScriptAbi.hpp"

#include <functional>

class PhObject;
class PhVariant;

// The engine's half of the script ABI: a PhVariant to and from its C face, and
// the functions a script library calls the engine through.

// The handle of the receiving library's script that an object runs, or 0.
using PhScriptOfObject = std::function<uint64_t(const PhVariant &object)>;

// Engine to script. What it allocates is freed with phFreeScriptValue.
PH_API PhScriptValue phToScriptValue(const PhVariant &value,
                                     const PhScriptOfObject &scriptOf = {});

// Script to engine. The value stays its producer's to free.
PH_API PhVariant phFromScriptValue(const PhScriptValue &value);

PH_API void phFreeScriptValue(const PhScriptValue &value);

// Installed into every library that is loaded. `runtime`: one with a language
// runtime inside, which each of them tells that it is about to return there.
PH_API const PhScriptHostApi *phScriptHostApi(bool runtime);

// A handle watching an object, lent to a script object while it is made: that
// keeps a handle of its own to its host.
class PH_API PhScriptWatch {
public:
  explicit PhScriptWatch(PhObject *object);
  ~PhScriptWatch();

  PhScriptWatch(const PhScriptWatch &) = delete;
  PhScriptWatch &operator=(const PhScriptWatch &) = delete;

  void *get() const { return _boxed; }

private:
  void *_boxed = nullptr;
};
