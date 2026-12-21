#pragma once

#include "os/PhSignalRouting.hpp"
#include "reflection/PhApi.hpp"
#include "scripting/PhScriptAbi.hpp"

#include <memory>
#include <string>

// One generation of a project's compiled scripts: a build produces a library,
// loading it is how its classes come to exist, and the next build produces
// another.
//
// ⚠️ Never unloaded. On glibc dlclose frees nothing once a thread has run a
// script -- the loader keeps the library for a thread-local destructor that has
// not run yet (measured: 356 kB a reload either way) -- and closing one under a
// live thread crashes the next load.
class PH_API PhScriptLibrary {
public:
  PhScriptLibrary(const PhScriptLibrary &) = delete;
  PhScriptLibrary &operator=(const PhScriptLibrary &) = delete;

  // Whose code is in it: only the scripts', or a language runtime as well (Go)
  // -- a heap, a collector and signal handlers of its own, one a generation.
  enum class Kind { Scripts, Runtime };

  // With the engine's half installed. Null when the file does not map, does
  // not export the API, or speaks another revision of it; `diagnostic` says
  // which.
  // ⚠️ A path nothing has loaded before: the loader answers a repeated name
  // with the mapping it already has, and the previous build would keep running.
  static std::shared_ptr<PhScriptLibrary>
  load(const std::string &path, Kind kind, std::string &diagnostic);

  // ⚠️ Asked for at each call and not kept: a runtime has to be told that a
  // thread is about to enter it.
  const PhScriptLibraryApi &api() const {
    if (_kind == Kind::Runtime)
      phEnterRuntimeModule();
    return _api;
  }

private:
  PhScriptLibrary() = default;

  Kind _kind = Kind::Scripts;
  PhScriptLibraryApi _api{};
};
