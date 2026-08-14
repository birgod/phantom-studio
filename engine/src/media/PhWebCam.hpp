#pragma once

#include "PhApi.hpp"
#include "PhMediaSource.hpp"
#include <PhVideoFrame.hpp>
#include <memory>
#include <stop_token>
#include <string>

/**
 * @brief Live webcam input device using SDL3 camera API.
 *
 * Not a resource: this is the runtime capture core. Resource and texture
 * classes reference or own it depending on their lifecycle needs.
 */
class PH_API PhWebCam : public PhMediaSource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWebCam();
  ~PhWebCam();

  PhWebCam(const PhWebCam &) = delete;
  PhWebCam &operator=(const PhWebCam &) = delete;
  PhWebCam(PhWebCam &&) = delete;
  PhWebCam &operator=(PhWebCam &&) = delete;

  void setDeviceName(const std::string &name);
  std::string getDeviceName() const;

  void setFormatKey(const std::string &key);
  std::string getFormatKey() const;

  // Queries about what exists, not about this capture: neither needs a camera
  // open, and asking through an instance is what forced one to exist just to
  // fill a dropdown.
  static std::string listDevices();
  static std::string listFormats(const std::string &deviceName);

  bool open() override;
  void close() override;
  bool isOpen() const override { return isCapturing(); }

  bool isCapturing() const;
  bool hasPermission() const;

  // Rises once per captured frame: the cheapest "is there anything new".
  uint64_t frameCount() const override;

  // The most recent frame; invalid before one arrives. RGBA8, from a pool --
  // holding it is what keeps its buffer out of circulation.
  PhVideoFrame acquireFrame() override;

private:
  void captureLoop(std::stop_token stopToken);
};
