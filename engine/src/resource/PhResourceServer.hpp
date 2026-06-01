#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhResource.hpp"
#include "PhSubsystem.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PH_API PhResourceServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhResourceServer();
  ~PhResourceServer() override;

  PhResourceServer(const PhResourceServer &) = delete;
  PhResourceServer &operator=(const PhResourceServer &) = delete;
  PhResourceServer(PhResourceServer &&) = delete;
  PhResourceServer &operator=(PhResourceServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  void setProjectRoot(std::string rootPath);
  std::string getProjectRoot() const;
  std::string resolvePath(const std::string &path) const;

  // Synchronous: blocks until enabled() completes, returns Ready resource
  template <typename T> std::shared_ptr<T> create(const std::string &id) {
    return std::static_pointer_cast<T>(
        createInternal(id, []() -> std::shared_ptr<PhResource> {
          return std::make_shared<T>();
        }));
  }

  std::shared_ptr<PhResource>
  createInternal(const std::string &id,
                 std::function<std::shared_ptr<PhResource>()> factory);

  // Asynchronous: returns immediately (Pending/Loading), poll isReady()
  template <typename T> std::shared_ptr<T> createAsync(const std::string &id) {
    return std::static_pointer_cast<T>(
        createAsyncInternal(id, []() -> std::shared_ptr<PhResource> {
          return std::make_shared<T>();
        }));
  }

  std::shared_ptr<PhResource>
  createAsyncInternal(const std::string &id,
                      std::function<std::shared_ptr<PhResource>()> factory);

  // Call once per frame on the main thread to finalize GPU/main-thread work
  void processPendingLoads();

  // Block until all cached resources reach Ready or Failed state
  void waitAll();

  void destroy(const std::string &id);
  void destroyAll();

  std::shared_ptr<PhResource> getById(const std::string &id) const;
  bool isCreated(const std::string &id) const;

  std::vector<std::string> getCreatedIds() const;
  size_t getCacheSize() const;

  bool registerResource(const std::string &name,
                        std::shared_ptr<PhResource> resource);
  bool unregisterResource(const std::string &name);
  std::shared_ptr<PhResource> getResource(const std::string &name) const;
  bool hasResource(const std::string &name) const;
  std::vector<std::string> getResourceNames() const;
};
