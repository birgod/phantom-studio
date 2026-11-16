#pragma once

#include "PhRosBackend.hpp"

#include <memory>
#include <mutex>

// A graph node's hold on ROS: the subscription or publisher it made. Every
// link made is known to the module, so the plugin can take them all back
// before it stops ROS (releaseAll) -- a scene still open keeps its nodes, but
// not their reach into a ROS that is going away. A node finding its handle
// gone makes a new one when ROS is there again.
class PhRosLink {
public:
  static std::shared_ptr<PhRosLink> make();
  // Drops every live link's handle. Called by the plugin before it shuts ROS
  // down.
  static void releaseAll();

  std::mutex mutex;
  std::unique_ptr<PhRosHandle> handle;

  void release() {
    std::lock_guard<std::mutex> lock(mutex);
    handle.reset();
  }

private:
  PhRosLink() = default;
};
