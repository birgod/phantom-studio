#include "PhSpoutSenders.hpp"

#include <mutex>
#include <set>

#include <SpoutSenderNames.h>

std::vector<std::string> PhSpoutSenders::available() {
  // One reader for the process: it caches the shared memory maps it has
  // opened, and is not safe to use from two threads at once.
  static std::mutex mutex;
  static spoutSenderNames names;

  std::set<std::string> found;
  {
    std::lock_guard lock(mutex);
    names.GetSenderNames(&found);
  }
  return {found.begin(), found.end()};
}
