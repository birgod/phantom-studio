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

  // --- Project root for "res://" path resolution ---
  void setProjectRoot(std::string rootPath);
  std::string getProjectRoot() const;

  // Resolve "res://..." to an absolute filesystem path
  std::string resolvePath(const std::string &path) const;

  // --- Resource lifecycle (main API) ---
  // create<T>: instantiates T, registers it under path, calls enabled().
  // The returned instance is empty — caller is responsible for loading
  // (e.g. resource->loadFromFile(...)).
  // Calling create<T> again with the same path returns the cached instance.
  template <typename T>
  std::shared_ptr<T> create(const std::string &path) {
    return std::static_pointer_cast<T>(
        createInternal(path, []() -> std::shared_ptr<PhResource> {
          return std::make_shared<T>();
        }));
  }

  // Internal: path resolution, dedup cache, setPath, enabled()
  std::shared_ptr<PhResource>
  createInternal(const std::string &path,
                 std::function<std::shared_ptr<PhResource>()> factory);

  // Destroy: disabled() → remove from cache
  void destroy(const std::string &path);
  void destroyAll();

  // --- Cache query ---
  std::shared_ptr<PhResource> getByPath(const std::string &path) const;
  bool isCreated(const std::string &path) const;

  // --- Query (for editor) ---
  std::vector<std::string> getCreatedPaths() const;
  size_t getCacheSize() const;

  // --- Named resource management (for procedural/runtime resources) ---
  bool registerResource(const std::string &name,
                        std::shared_ptr<PhResource> resource);
  bool unregisterResource(const std::string &name);
  std::shared_ptr<PhResource> getResource(const std::string &name) const;
  bool hasResource(const std::string &name) const;
  std::vector<std::string> getResourceNames() const;
};
