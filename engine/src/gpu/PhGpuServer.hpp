#pragma once

#include "core/PhSubsystem.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"
#include "PhEngineConfig.hpp"

#include <functional>
#include <memory>
#include <mutex>
#include <vector>

class PhGpuDevice;

class PH_API PhGpuServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // config.gpu says whether failing to get a device fails initialize();
  // config.gpuValidation asks for the API's validation layer.
  explicit PhGpuServer(const PhEngineConfig &config = {});
  ~PhGpuServer() override;

  PhGpuServer(const PhGpuServer &) = delete;
  PhGpuServer &operator=(const PhGpuServer &) = delete;
  PhGpuServer(PhGpuServer &&) = delete;
  PhGpuServer &operator=(PhGpuServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  bool isInitialized() const;

  // Null when the engine runs without a GPU (PhEngineConfig::gpu): everything
  // that draws asks and does nothing.
  PhGpuDevice *device();
  const PhGpuDevice *device() const;

  // MSAA sample count shared by all scene render passes
  // (highest device-supported count up to 4x, clamped at initialization)
  PhGpuSampleCount msaaSampleCount() const;

  // Run at the start of finalize(), before the device is destroyed. Caches that
  // outlive this server (e.g. pipelines shared by every instance of a
  // component) register here to release their GPU objects while the device is
  // still alive, instead of leaking them and then binding them against the next
  // device. Handlers are dropped with the server, so a cache re-registers when
  // it next builds against a new one. Any thread.
  void addDeviceTeardownHandler(std::function<void()> handler);

  // Serializes all GPU render/download work across threads (runtime loop
  // threads, thumbnail worker, offscreen previews, render-texture readback).
  // Hold it around any command-buffer submit that touches shared targets.
  // Timed, so that work that can wait for another frame -- an editor preview
  // -- can give up on it rather than queue behind a show (try_lock_until).
  static std::timed_mutex &renderMutex();
};
