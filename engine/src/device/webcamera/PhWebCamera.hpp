#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>

class PhImage;

/**
 * @brief One camera opened through SDL3's camera API: the capture itself.
 *
 * Not a resource: PhWebCameraResource is the asset, and several of those naming
 * one camera share one of these (PhWebCameraDevices). Frames are handed to the
 * listeners on the capture thread as they arrive, RGBA8 from a pool -- holding
 * one is what keeps its buffer out of circulation.
 */
class PH_API PhWebCamera {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // A new frame and the camera's own timestamp for it (ns, 0 when it gives
  // none). Called on the capture thread; keep it short.
  using FrameListener =
      std::function<void(std::shared_ptr<const PhImage>, uint64_t timestampNs)>;
  // Whether the camera is open and sending, and what it is ("640x480 MJPG
  // 30fps") or why not. Called on adding, then on every change, on the
  // capture thread.
  using StateListener =
      std::function<void(bool connected, const std::string &)>;

  PhWebCamera();
  ~PhWebCamera();

  PhWebCamera(const PhWebCamera &) = delete;
  PhWebCamera &operator=(const PhWebCamera &) = delete;

  void setDeviceName(const std::string &name);
  std::string getDeviceName() const;

  void setFormatKey(const std::string &key);
  std::string getFormatKey() const;

  // Queries about what exists, not about this capture: neither needs a camera
  // open, and asking through an instance is what forced one to exist just to
  // fill a dropdown.
  static std::string listDevices();
  static std::string listFormats(const std::string &deviceName);

  // Start capturing: the camera is opened when it is there, and opened again
  // when it was lost (unplugged, or silent for seconds) and comes back. True
  // once capturing has started, whether or not the camera is there yet.
  bool open();
  void close();

  bool isCapturing() const;
  bool isConnected() const;
  // Capturing, and the camera it names is not among those SDL lists.
  bool isWaitingForMissing() const;
  bool hasPermission() const;

  // Returns an id for removeFrameListener. Removing waits for a call in
  // progress, so what the listener captured may go right after.
  uint64_t addFrameListener(FrameListener listener);
  void removeFrameListener(uint64_t id);
  uint64_t addStateListener(StateListener listener);
  void removeStateListener(uint64_t id);

private:
  void captureLoop(std::stop_token stopToken);
  // On the capture thread.
  bool openDevice();
  void closeDevice(const std::string &why);
};
