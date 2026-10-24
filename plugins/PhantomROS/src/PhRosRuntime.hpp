#pragma once

#include <string>

class PhRosBackend;

// ROS in this process, started on first use and stopped with the plugin.
//
// Starting is three steps, any of which can fail on a machine that is not set
// up for ROS: find the installation (PhRosSettings::rosRoot, PH_ROS_ROOT,
// AMENT_PREFIX_PATH, the one the plugin was built against), make its
// libraries reachable -- the engine opts the process into the safe DLL search
// order, so PATH is not searched and each directory is added explicitly -- and
// map PhantomROSBridge, which links them. The plugin itself never links ROS,
// so all of that is decided here, at run time, with a reason to show when it
// does not work out.
//
// The bridge is pinned once mapped: ROS's middleware keeps threads and static
// state in its own libraries, and unmapping them under that is not something
// they survive. A plugin reload reuses it.
class PhRosRuntime {
public:
  // The running backend, starting ROS when it is not yet. Null when it cannot
  // run, with the reason in status(). A failed start is retried at most every
  // few seconds, so a caller polling this does not hammer the loader.
  static PhRosBackend *acquire();

  // What the runtime is doing, for the property panel: "running (ROS at
  // ...)", or why it is not.
  static std::string status();

  // Stops ROS. Called by the plugin before it is unloaded, after every device
  // has let go of its handles.
  static void shutdown();

  // Where PhantomROSBridge is looked for instead of beside this module. For
  // tests, which compile the plugin's sources into an executable elsewhere.
  static void setBridgeDirectory(const std::string &directory);
};
