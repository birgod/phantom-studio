#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhSensor.hpp"
#include "PhSubsystem.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhSensorProvider;
class PhSensorDevice;

// Engine subsystem for sensors: depth cameras, rangefinders, LiDARs, IMUs,
// real or simulated. Three roles, the same three PhRfidServer has:
//
//   * Provider registry: backends are supplied by plugins via
//     registerProvider(). A built-in mock provider is registered at
//     initialize() so graphs run on a desktop with no hardware. Every provider
//     stays live at once -- see PhSensorProvider.
//   * Exclusive device ownership with subscriber fan-out: one handle per
//     device, opened on the first subscription and closed with the last, so
//     several nodes and scenes share one physical sensor. Each subscription
//     says what it needs (a PhSensorConfig); the device runs the union, and is
//     restarted when that union grows or shrinks.
//   * A thread per open device. The handle is blocking and single threaded;
//     its loop pulls frames, publishes them as one immutable
//     PhSensorFrameSet, and runs settings changes between pulls.
//
// Consumers either take frames as they arrive (a callback, on the device's
// thread) or sample the newest set (latestFrames) from wherever they run --
// what a graph node does once per step.
class PH_API PhSensorServer : public PhSubsystem, public PhObject {
public:
  using Subscription = uint64_t;
  using FrameSetPtr = std::shared_ptr<const PhSensorFrameSet>;
  // Runs on the device's thread and must be short.
  using FrameCallback = std::function<void(const FrameSetPtr &frames)>;

  PhSensorServer();
  ~PhSensorServer() override;

  PhSensorServer(const PhSensorServer &) = delete;
  PhSensorServer &operator=(const PhSensorServer &) = delete;
  PhSensorServer(PhSensorServer &&) = delete;
  PhSensorServer &operator=(PhSensorServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  // ── Providers ──────────────────────────────────────────────────────────
  void registerProvider(const std::shared_ptr<PhSensorProvider> &provider);
  // Closes every device this provider opened before dropping it: the handles
  // and their threads are that module's code, and a plugin is unmapped right
  // after it calls this.
  void unregisterProvider(const std::string &name);
  bool hasProvider(const std::string &name) const;
  std::vector<std::string> getProviderNames() const;

  // ── Devices ────────────────────────────────────────────────────────────
  // Every provider's devices, ids qualified with the provider name. Drives the
  // editor dropdown; a best-effort snapshot (a device can be unplugged before
  // the id is used).
  std::vector<PhSensorDeviceInfo> listDevices() const;
  // The same, ids only: the reflected form, for scripts and the MCP tools,
  // which cannot carry the struct.
  std::vector<std::string> getDeviceIds() const;

  // Claim a device, keeping it open until the last claim is released, and ask
  // for the streams in `config`. With a callback, every frame set is delivered
  // as well; without, the subscription is a hold whose frames are read with
  // latestFrames().
  //
  // Returns 0 when the id resolves to no provider or the device cannot open.
  // A device that opens but cannot start (in use by another program, say) is
  // still subscribed: its thread keeps trying, so plugging it back in or
  // closing the other program brings the frames without a restart.
  Subscription subscribe(const std::string &deviceId,
                         const PhSensorConfig &config,
                         FrameCallback callback = {});
  void unsubscribe(Subscription subscription);
  // Change what a subscription asks for, keeping its place: the device is
  // restarted once with the new union, and the subscription's profiles keep
  // the precedence they had. False when the subscription is gone.
  bool reconfigure(Subscription subscription, const PhSensorConfig &config);

  // The newest frames of an open device; null before the first arrives.
  FrameSetPtr latestFrames(const std::string &deviceId) const;
  // What the device is running: the union of its subscriptions.
  PhSensorConfig activeConfig(const std::string &deviceId) const;
  bool isStreaming(const std::string &deviceId) const;

  // ── Settings ───────────────────────────────────────────────────────────
  // Both run on the device's thread, between frame pulls, and block until
  // they have. Empty / false when the device is not open.
  std::vector<PhSensorOption> getOptions(const std::string &deviceId);
  bool setOption(const std::string &deviceId, const std::string &name,
                 float value);

  // Run `request` on the device's own thread, between frame pulls. Blocks the
  // calling thread until it has run. False when the device is not open, or the
  // request could not be delivered before the device closed.
  bool runOnDevice(const std::string &deviceId,
                   const std::function<void(PhSensorDevice &)> &request);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
