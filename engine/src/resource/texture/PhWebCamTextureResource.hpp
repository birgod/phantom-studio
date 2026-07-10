#pragma once

#include "PhApi.hpp"
#include "PhTextureResource.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>

class PhImage;

/**
 * @brief Live webcam texture using SDL3 camera API
 *
 * Captures frames from a camera device in a background thread and uploads them
 * to the GPU on each update() call.
 *
 * Device and format are selected via string properties:
 *   tex->setDeviceName("Built-in Camera");
 *   tex->setFormatKey("1280x720 SDL_PIXELFORMAT_NV12 30fps");
 *
 * Both properties expose an options list through the reflection system
 * so the property editor can render them as dropdowns automatically.
 */
class PH_API PhWebCamTextureResource : public PhTextureResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWebCamTextureResource();
  ~PhWebCamTextureResource() override;

  PhWebCamTextureResource(const PhWebCamTextureResource &) = delete;
  PhWebCamTextureResource &operator=(const PhWebCamTextureResource &) = delete;
  PhWebCamTextureResource(PhWebCamTextureResource &&) = delete;
  PhWebCamTextureResource &operator=(PhWebCamTextureResource &&) = delete;

  // Device selection — display name of the camera (e.g. "Logitech C920")
  void setDeviceName(const std::string &name);
  std::string getDeviceName() const;

  // Format selection — key string produced by formatSpecToKey()
  // e.g. "1280x720 SDL_PIXELFORMAT_NV12 30fps"
  void setFormatKey(const std::string &key);
  std::string getFormatKey() const;

  // Options providers — return newline-separated lists used by the
  // property editor to populate the dropdown for each property
  std::string getDeviceListStr() const;
  std::string getFormatListStr() const;

  // State queries
  bool isCapturing() const;
  bool hasPermission() const;

  // Latest captured frame as a CPU image copy (thread-safe), independent of GPU
  // upload. Lets a node graph consume the camera without a display. Null until
  // a frame has been captured.
  std::shared_ptr<PhImage> acquireFrame() const;
  std::shared_ptr<PhImage> acquireImage() const override {
    return acquireFrame();
  }

  // Upload latest captured frame to GPU.
  // Called automatically each frame by the renderer / texture source.
  void prepareGpuResources() override;
  void update() override;
  bool isLive() const override { return true; }

protected:
  void onEnable() override;
  void onDisable() override;

private:
  void captureLoop(std::stop_token stopToken);
};
