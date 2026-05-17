#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include <memory>
#include <string>

/**
 * @brief Scene definition resource
 *
 * PhSceneAsset holds the serialized JSON definition of a scene and is managed
 * by PhResourceServer like any other resource. Use PhSceneServer::createFromAsset()
 * to instantiate a running PhScene from this asset.
 */
class PH_API PhSceneAsset : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSceneAsset();
  ~PhSceneAsset() override;

  PhSceneAsset(const PhSceneAsset &) = delete;
  PhSceneAsset &operator=(const PhSceneAsset &) = delete;
  PhSceneAsset(PhSceneAsset &&) = delete;
  PhSceneAsset &operator=(PhSceneAsset &&) = delete;

  // Raw serialized scene data (JSON)
  const std::string &getData() const;
  void setData(std::string data);

  // File I/O
  bool loadFromFile(const std::string &path);
  bool saveToFile(const std::string &path) const;

protected:
  void enabled() override;
  void disabled() override;
};
