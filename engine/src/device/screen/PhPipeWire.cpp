#ifdef __linux__

#include "device/screen/PhPipeWire.hpp"

#include "core/PhLog.hpp"

#include <dlfcn.h>

const PhPipeWire *PhPipeWire::get() {
  // Never closed: it has threads and locks of its own.
  static const PhPipeWire *const library = []() -> const PhPipeWire * {
    void *handle = dlopen("libpipewire-0.3.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!handle)
      return nullptr;
    static PhPipeWire made;
#define PH_PIPEWIRE_FIND(name)                                                 \
  made.name = reinterpret_cast<decltype(made.name)>(dlsym(handle, #name));     \
  if (!made.name) {                                                            \
    PH_LOG_WARN("PhPipeWire: the machine's library has no {}", #name);         \
    return nullptr;                                                            \
  }
    PH_PIPEWIRE_FUNCTIONS(PH_PIPEWIRE_FIND)
#undef PH_PIPEWIRE_FIND
    made.pw_init(nullptr, nullptr);
    return &made;
  }();
  return library;
}

#endif
