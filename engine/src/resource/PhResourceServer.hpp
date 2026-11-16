#pragma once

#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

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

  // Synchronous: loads CPU data now, returns a Ready resource
  template <typename T> std::shared_ptr<T> create(const std::string &id) {
    return std::static_pointer_cast<T>(
        createInternal(id, []() -> std::shared_ptr<PhResource> {
          return std::make_shared<T>();
        }));
  }

  std::shared_ptr<PhResource>
  createInternal(const std::string &id,
                 std::function<std::shared_ptr<PhResource>()> factory);
  std::shared_ptr<PhResource> create(const std::string &typeName,
                                     const std::string &id);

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
  std::shared_ptr<PhResource> createAsync(const std::string &typeName,
                                          const std::string &id);

  // Call once per frame on the main thread to finalize GPU/main-thread work
  void processPendingLoads();

  // Queue a resource definition change for reload. Thread-safe; the queued
  // reload is processed later by a scene runtime at its safe point. This is the
  // boundary an editor uses instead of mutating a live resource directly.
  void queueReload(const std::string &id);
  void queueReload(PhResource &resource);

  // Drain the reload queue and reload the affected cached resources on the
  // calling thread. Invoked by a scene runtime inside its step ordering so the
  // reload is mutually excluded with render/update.
  void processQueuedReloads();

  // Runtime safe point for resource lifecycle work. Finalizes async resources
  // that require the owner thread, then applies queued definition reloads.
  void processRuntimeSafePoint();

  // Block until all cached resources reach Ready or Failed state
  void waitAll();

  void destroy(const std::string &id);
  void destroyAll();

  std::shared_ptr<PhResource> getById(const std::string &id) const;
  bool isCreated(const std::string &id) const;

  std::vector<std::string> getCreatedIds() const;
  size_t getCacheSize() const;
};
