#include "PhNdiRuntime.hpp"
#include <PhLog.hpp>
#include <mutex>

namespace {
bool g_available = false;
std::string g_error;

void initializeOnce() {
  // Documented to return false on a CPU without the instruction set the
  // runtime needs. Everything else about "is NDI here" is settled at link
  // time, since the library ships with the plugin.
  g_available = NDIlib_initialize();
  if (!g_available) {
    g_error = "NDI runtime does not support this CPU";
    PH_LOG_WARN("PhantomNDI: {}", g_error);
    return;
  }
  PH_LOG_INFO("PhantomNDI: runtime ready ({})", NDIlib_version());
}
} // namespace

bool PhNdiRuntime::available() {
  static std::once_flag once;
  std::call_once(once, initializeOnce);
  return g_available;
}

const std::string &PhNdiRuntime::error() {
  available();
  return g_error;
}
