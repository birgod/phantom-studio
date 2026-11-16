#include "PhDotNetBridge.hpp"

#include <core/PhLog.hpp>
#include "PhDotNetHost.hpp"

namespace {

PhDotNetBridge *g_bridge = nullptr;

// Assembly-qualified: the namespace a script types (PhantomEngine) and the
// assembly name (PhantomDotNet) are different things, and this is the one place
// both have to be spelled out.
const char *kBridgeType = "PhantomEngine.DotNet.Bridge, PhantomDotNet";

} // namespace

bool PhDotNetBridge::resolve(PhDotNetHost &host,
                             const std::string &assemblyPath) {
  _ready = false;

  auto entry = [&](const char *name) {
    void *fn = host.resolveFunction(assemblyPath, kBridgeType, name);
    if (!fn)
      PH_LOG_WARN("DotNet: the bridge has no entry named '{}'", name);
    return fn;
  };

  _runtimeVersion = reinterpret_cast<char *(*)()>(entry("RuntimeVersion"));
  _freeString = reinterpret_cast<void (*)(char *)>(entry("FreeString"));
  _install =
      reinterpret_cast<void (*)(const PhDotNetHostApi *)>(entry("Install"));
  _loadScripts =
      reinterpret_cast<char *(*)(const char *)>(entry("LoadScripts"));
  _createInstance = reinterpret_cast<int64_t (*)(const char *, void *)>(
      entry("CreateInstance"));
  _destroyInstance =
      reinterpret_cast<void (*)(int64_t)>(entry("DestroyInstance"));
  _instanceHas = reinterpret_cast<int32_t (*)(int64_t, const char *)>(
      entry("InstanceHas"));
  _instanceGet = reinterpret_cast<PhDotNetValue (*)(int64_t, const char *)>(
      entry("InstanceGet"));
  _instanceSet =
      reinterpret_cast<int32_t (*)(int64_t, const char *, PhDotNetValue)>(
          entry("InstanceSet"));
  _instanceCall = reinterpret_cast<PhDotNetValue (*)(
      int64_t, const char *, const PhDotNetValue *, int32_t)>(
      entry("InstanceCall"));

  // All or nothing: a half-resolved bridge would fail later, somewhere less
  // obvious than here.
  _ready = _runtimeVersion && _freeString && _install && _loadScripts &&
           _createInstance && _destroyInstance && _instanceHas &&
           _instanceGet && _instanceSet && _instanceCall;
  return _ready;
}

PhDotNetBridge *phDotNetBridge() { return g_bridge; }

void phSetDotNetBridge(PhDotNetBridge *bridge) { g_bridge = bridge; }
