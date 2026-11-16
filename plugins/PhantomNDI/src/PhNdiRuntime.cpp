#include "PhNdiRuntime.hpp"

#include <core/PhLog.hpp>

#include <mutex>

namespace {
std::mutex g_mutex;
bool g_initialized = false;
bool g_available = false;
std::string g_error;

// Caller holds g_mutex.
void ensureInitialized() {
  if (g_initialized)
    return;
  g_initialized = true;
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
  std::lock_guard lock(g_mutex);
  ensureInitialized();
  return g_available;
}

const std::string &PhNdiRuntime::error() {
  std::lock_guard lock(g_mutex);
  ensureInitialized();
  return g_error;
}

void PhNdiRuntime::shutdown() {
  std::lock_guard lock(g_mutex);
  if (!g_initialized)
    return;
  if (g_available)
    NDIlib_destroy();
  g_initialized = false;
  g_available = false;
  g_error.clear();
}
