#pragma once

#include "reflection/PhApi.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Which plugin brought a provider a project names by text: a physics backend
// ("jolt"), an ML backend, a way of tracking faces ("OpenCV YuNet"). Types say
// whose they are through the type registry; these are objects handed to a
// server, so the server says so here when one is registered.
//
// The plugin server opens a Scope around each plugin's initialize(), which is
// where plugins register what they provide. Anything noted outside a scope is
// the engine's own.
namespace PhProvided {

// Called by a server as it takes a provider in. `kind` names the server's set
// ("physics", "ml", "face" ...); the same name in two kinds is two things.
PH_API void note(std::string_view kind, std::string_view name);

// The plugin that noted `name` under `kind`; empty for the engine's own and for
// a name nobody noted (see isKnown).
PH_API std::string ownerOf(std::string_view kind, std::string_view name);
PH_API bool isKnown(std::string_view kind, std::string_view name);

// Every plugin that provides something of `kind`.
PH_API std::vector<std::string> ownersOf(std::string_view kind);

// What an empty name means for `kind`, asked of the server that knows. A
// project that names no physics backend runs on the default one, and that is
// the one it needs.
PH_API void setDefault(std::string_view kind,
                       std::function<std::string()> resolver);
PH_API std::string defaultOf(std::string_view kind);

// The plugin whose scope is open on this thread; empty for the engine. What
// else a plugin registers from its initialize() (a subsystem) is its own by
// the same scope.
PH_API std::string current();

// Noting on this thread is on behalf of `plugin` while the scope lives.
class PH_API Scope {
public:
  explicit Scope(std::string plugin);
  ~Scope();
  Scope(const Scope &) = delete;
  Scope &operator=(const Scope &) = delete;

private:
  std::string _previous;
};

} // namespace PhProvided
