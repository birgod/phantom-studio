#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhResource.hpp"
#include "PhServerInterface.hpp"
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

  // Resource management
  bool registerResource(const std::string &name,
                        std::shared_ptr<PhResource> resource);
  bool unregisterResource(const std::string &name);
  std::shared_ptr<PhResource> getResource(const std::string &name) const;
  bool hasResource(const std::string &name) const;

  // Batch operations
  void updateAllResources(double deltaTime);
  void startAllResources();
  void stopAllResources();

  // Query
  size_t getResourceCount() const;
  std::vector<std::string> getResourceNames() const;
};
