#pragma once

#include "plugin/PhPluginTypes.hpp"
#include "reflection/PhApi.hpp"

#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

// The plugins that are on their way here from the release, asked for by id
// (PhPluginServer::installReleased). The network is waited for on a thread of
// its own. Installing is the engine's thread's: it maps a library, whose types
// then come into the registry.
class PH_API PhPluginInstalls {
public:
  // On the engine's thread, with the file that was downloaded.
  using Install = std::function<PhPluginInstall(const std::string &archive)>;

  // By the thread that steps the engine. `index` is where the list of plugins
  // is, by itself the one of this build's release.
  explicit PhPluginInstalls(Install install, std::string index = {});
  ~PhPluginInstalls();
  PhPluginInstalls(const PhPluginInstalls &) = delete;
  PhPluginInstalls &operator=(const PhPluginInstalls &) = delete;

  // Any thread, and as often as wanted for one plugin: it is fetched once, and
  // waited for up to `waitMs` (30 s at most) each time. Until it is there,
  // `downloading` says so. On the engine's own thread, where nothing would be
  // installed while it waits, all of it is done before this returns.
  PhPluginInstall install(const std::string &id, int waitMs);
  // False when it is not on its way.
  bool stop(const std::string &id);
  // All of them, and whoever waits for one has gone when this returns. By the
  // engine's thread.
  void stopAll();

private:
  class Fetch;

  const Install _install;
  const std::string _index;
  const std::thread::id _engineThread;

  std::mutex _mutex;
  std::condition_variable _left;
  int _waiting = 0;
  std::map<std::string, std::shared_ptr<Fetch>> _fetches;
};
