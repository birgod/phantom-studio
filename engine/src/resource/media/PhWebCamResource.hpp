#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include <memory>
#include <string>

class PhImage;
class PhWebCam;

/**
 * @brief Shared webcam media resource.
 *
 * Owns a PhWebCam runtime object and exposes it through the resource lifecycle
 * so scenes, node graphs, and textures can share one capture device.
 */
class PH_API PhWebCamResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWebCamResource();
  ~PhWebCamResource() override;

  PhWebCamResource(const PhWebCamResource &) = delete;
  PhWebCamResource &operator=(const PhWebCamResource &) = delete;
  PhWebCamResource(PhWebCamResource &&) = delete;
  PhWebCamResource &operator=(PhWebCamResource &&) = delete;

  void setDeviceName(const std::string &name);
  std::string getDeviceName() const;

  void setFormatKey(const std::string &key);
  std::string getFormatKey() const;

  std::string getDeviceListStr() const;
  std::string getFormatListStr() const;

  bool isCapturing() const;
  bool hasPermission() const;

  std::shared_ptr<PhImage> acquireFrame() const;

protected:
  void onEnable() override;
  void onDisable() override;
};
