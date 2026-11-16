#include "scripting/PhScriptHook.hpp"

#include "scripting/PhScriptInstance.hpp"

#include <string>
#include <vector>

namespace {

// What is currently dispatching, per thread.
//
// Per thread because that is the only scope a re-entrant call can cross: a
// script's super() runs on the same stack as the virtual that called it. Two
// threads updating two objects are unrelated, and sharing a set between them
// would serialise them for nothing.
//
// A vector rather than a set: the depth here is the depth of super() calls,
// which is one or two, and a linear scan of two is faster than hashing.
struct Entry {
  const PhObject *object;
  std::string hook;
};

thread_local std::vector<Entry> g_dispatching;

} // namespace

namespace PhScriptHook {

bool isDispatching(const PhObject *object, std::string_view hook) {
  for (const Entry &entry : g_dispatching)
    if (entry.object == object && entry.hook == hook)
      return true;
  return false;
}

Dispatching::Dispatching(const PhObject *object, std::string_view hook)
    : _object(object), _hook(hook) {
  if (isDispatching(object, hook))
    return;
  g_dispatching.push_back({object, std::string(hook)});
  _entered = true;
}

Dispatching::~Dispatching() {
  if (_entered)
    g_dispatching.pop_back();
}

PhVariant call(PhObject *object, std::string_view hook,
               std::span<const PhVariant> args, bool &handled) {
  handled = false;
  if (!object)
    return {};

  // Nothing is scripted here, which is the common case and has to stay cheap:
  // one null check on a pointer the object already holds.
  PhScriptHost *host = object->scriptHost();
  if (!host)
    return {};

  PhScriptInstance *instance = host->scriptInstance();
  if (!instance || !instance->hasMember(hook))
    return {};

  // Already inside this hook on this object: the script is calling the base
  // implementation, and this is where that call turns back into the engine's
  // own body rather than into the script again.
  Dispatching guard(object, hook);
  if (!guard.entered())
    return {};

  handled = true;
  return instance->call(hook, args);
}

} // namespace PhScriptHook
