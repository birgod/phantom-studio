#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

enum class PhFileChange { Created, Modified, Removed };

struct PH_API PhFileEvent {
  std::string path;
  PhFileChange change = PhFileChange::Modified;
};

// Watches files and directories for changes outside the engine.
//
// Events are queued and handed over by poll(); nothing is delivered on the
// watcher's own thread. That is deliberate: every consumer here (script
// reload, resource reload) has to act at a safe point in the frame anyway, so
// a callback arriving mid-frame would only have to be queued again.
//
// General on purpose -- scripts are the first user, but an externally edited
// texture or shader wants exactly the same thing.
class PH_API PhFileWatcher {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFileWatcher();
  ~PhFileWatcher();

  PhFileWatcher(const PhFileWatcher &) = delete;
  PhFileWatcher &operator=(const PhFileWatcher &) = delete;

  // Watching the same path twice is harmless. A file is watched through its
  // directory, because editors replace rather than rewrite: the inode a
  // save produces is a different one, and a watch on the old file would go
  // quiet exactly when it mattered.
  bool watch(const std::string &path);
  void unwatch(const std::string &path);
  void clear();

  bool isWatching(const std::string &path) const;
  size_t watchCount() const;

  // Take everything seen since the last call. Coalesced per path: a burst of
  // writes is one event, which is what a reload wants.
  std::vector<PhFileEvent> poll();
};
