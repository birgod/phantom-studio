#pragma once

// The SDK headers use NULL and the fixed-width integer types without including
// anything for them; the standard headers come first, so they are there. This
// is the one place the SDK is pulled in: everything else in the plugin
// includes this header rather than the SDK's.
#include <cstddef>
#include <cstdint>
#include <string>

#include <Processing.NDI.Lib.h>

// Whether NDI can actually run here.
//
// The library is linked, and its shared object ships beside the plugin, so
// "installed?" is not a question. What remains is that NDIlib_initialize()
// declines on a CPU the runtime does not support, which is a normal answer and
// has to become "this target is not offered" rather than a failure later.
class PhNdiRuntime {
public:
  // Initializes on first call. False when the runtime will not run here.
  static bool available();

  // Why it is unavailable, for the editor to show. Empty when it is available.
  static const std::string &error();

  // Closes the runtime. ⚠️ Every NDI object -- senders, receivers, finders --
  // must be gone first, and nothing may be created afterwards until the next
  // available() initializes it again.
  static void shutdown();
};
