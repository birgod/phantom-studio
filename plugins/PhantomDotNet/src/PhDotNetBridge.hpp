#pragma once

#include "PhDotNetInterop.hpp"

#include <string>

class PhDotNetHost;

// The managed entry points, resolved once.
//
// Everything the engine calls into managed code goes through here, so the set
// of functions crossing the boundary is visible in one place rather than
// scattered over whichever file happened to need one.
class PhDotNetBridge {
public:
  // Resolves every entry against a started host. False when the assembly did
  // not answer, in which case C# scripting stays off and the rest of the editor
  // is unaffected.
  bool resolve(PhDotNetHost &host, const std::string &assemblyPath);
  bool isReady() const { return _ready; }

  char *runtimeVersion() const { return _runtimeVersion(); }
  void freeString(char *text) const {
    if (text)
      _freeString(text);
  }
  void install(const PhDotNetHostApi *api) const { _install(api); }

  // Compiles nothing: takes an assembly that is already built and returns a
  // JSON description of the script classes in it.
  char *loadScripts(const char *assemblyPath) const {
    return _loadScripts(assemblyPath);
  }

  // Live instances, keyed by an opaque handle. 0 means none.
  int64_t createInstance(const char *className, void *host) const {
    return _createInstance(className, host);
  }
  void destroyInstance(int64_t handle) const { _destroyInstance(handle); }
  bool instanceHas(int64_t handle, const char *name) const {
    return _instanceHas(handle, name) != 0;
  }
  PhDotNetValue instanceGet(int64_t handle, const char *name) const {
    return _instanceGet(handle, name);
  }
  bool instanceSet(int64_t handle, const char *name,
                   PhDotNetValue value) const {
    return _instanceSet(handle, name, value) != 0;
  }
  PhDotNetValue instanceCall(int64_t handle, const char *name,
                             const PhDotNetValue *args, int32_t count) const {
    return _instanceCall(handle, name, args, count);
  }

private:
  bool _ready = false;

  char *(*_runtimeVersion)() = nullptr;
  void (*_freeString)(char *) = nullptr;
  void (*_install)(const PhDotNetHostApi *) = nullptr;
  char *(*_loadScripts)(const char *) = nullptr;
  int64_t (*_createInstance)(const char *, void *) = nullptr;
  void (*_destroyInstance)(int64_t) = nullptr;
  int32_t (*_instanceHas)(int64_t, const char *) = nullptr;
  PhDotNetValue (*_instanceGet)(int64_t, const char *) = nullptr;
  int32_t (*_instanceSet)(int64_t, const char *, PhDotNetValue) = nullptr;
  PhDotNetValue (*_instanceCall)(int64_t, const char *, const PhDotNetValue *,
                                 int32_t) = nullptr;
};

// The one bridge the plugin set up, or null before it did.
PhDotNetBridge *phDotNetBridge();
void phSetDotNetBridge(PhDotNetBridge *bridge);
