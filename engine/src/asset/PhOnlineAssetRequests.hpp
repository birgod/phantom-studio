#pragma once

#include "asset/PhAssetSourceServer.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// What PhAssetSourceServer does for who names things, rather than having what a
// source gave: it keeps what was found by its id, and what is on its way into
// the project. Its methods are the server's, which say what they do. Any
// thread.
class PhOnlineAssetRequests {
public:
  explicit PhOnlineAssetRequests(PhAssetSourceServer &server);
  ~PhOnlineAssetRequests();
  PhOnlineAssetRequests(const PhOnlineAssetRequests &) = delete;
  PhOnlineAssetRequests &operator=(const PhOnlineAssetRequests &) = delete;

  PhOnlineAssetPage find(const std::string &source, const std::string &words,
                         const std::string &kind, const std::string &category,
                         const std::string &license, const std::string &sort,
                         int offset, int limit);
  std::vector<PhOnlineAssetCategory> categoriesOf(const std::string &source,
                                                  const std::string &kind);
  std::vector<PhOnlineAssetVariant> sizesOf(const std::string &source,
                                            const std::string &id);
  PhOnlineAssetArrival add(const std::string &source, const std::string &id,
                           const std::string &size, double scale, int waitMs);
  bool stopAdding(const std::string &source, const std::string &id);
  // All that is on its way.
  void stop();

private:
  class Arriving;
  // The source, and what it calls the thing.
  using Key = std::pair<std::string, std::string>;

  PhAssetSourceInfo sourceCalled(const std::string &name) const;
  PhOnlineAsset known(const std::string &source, const std::string &id) const;

  PhAssetSourceServer &_server;
  mutable std::mutex _mutex;
  std::map<Key, PhOnlineAsset> _known;
  // And the size asked for.
  std::map<std::pair<Key, std::string>, std::shared_ptr<Arriving>> _arriving;
};
