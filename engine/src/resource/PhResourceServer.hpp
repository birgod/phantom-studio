#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhResource.hpp"
#include "PhServerInterface.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PH_API PhResourceServer : public PhServerInterface, public PhObject {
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

  // --- Asset root for "assets://" path resolution (file I/O only) ---
  void setProjectRoot(std::string rootPath);
  std::string getProjectRoot() const;
  std::string resolvePath(const std::string &path) const;

  // --- Resource lifecycle (ID-keyed) ---
  // create<T>: instantiates T, registers it under the asset ID, calls
  // enabled(). Calling create<T> again with the same ID returns the cached
  // instance.
  template <typename T> std::shared_ptr<T> create(const std::string &id) {
    return std::static_pointer_cast<T>(
        createInternal(id, []() -> std::shared_ptr<PhResource> {
          return std::make_shared<T>();
        }));
  }

  std::shared_ptr<PhResource>
  createInternal(const std::string &id,
                 std::function<std::shared_ptr<PhResource>()> factory);

  void destroy(const std::string &id);
  void destroyAll();

  // --- Cache query ---
  std::shared_ptr<PhResource> getById(const std::string &id) const;
  bool isCreated(const std::string &id) const;

  // --- Query (for editor) ---
  std::vector<std::string> getCreatedIds() const;
  size_t getCacheSize() const;

  // --- Named resource management (for procedural/runtime resources) ---
  bool registerResource(const std::string &name,
                        std::shared_ptr<PhResource> resource);
  bool unregisterResource(const std::string &name);
  std::shared_ptr<PhResource> getResource(const std::string &name) const;
  bool hasResource(const std::string &name) const;
  std::vector<std::string> getResourceNames() const;
};
