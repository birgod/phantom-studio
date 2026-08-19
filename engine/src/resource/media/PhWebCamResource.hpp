#pragma once

#include "PhApi.hpp"
#include "PhMediaResource.hpp"
#include <PhVideoFrame.hpp>
#include <memory>
#include <string>

class PhWebCam;

/**
 * @brief Shared webcam media resource.
 *
 * Owns a PhWebCam runtime object and exposes it through the resource lifecycle
 * so scenes, node graphs, and textures can share one capture device.
 */
class PH_API PhWebCamResource : public PhMediaResource {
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

  // Rises once per captured frame; consumers compare it rather than the pixels.
  uint64_t frameCount() const;
  PhVideoFrame acquireFrame() const;

  // The shared capture. Every consumer of one camera gets the same object --
  // there is one device and one "now".
  std::shared_ptr<PhMediaSource> openSource() override;

  // There is one device and one "now": nothing to seek to.
  bool isPositioned() const override { return false; }

protected:
  void onEnable() override;
  void onDisable() override;
};
