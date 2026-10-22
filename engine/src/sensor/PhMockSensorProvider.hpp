#pragma once

#include "PhApi.hpp"
#include "PhSensorProvider.hpp"
#include <memory>
#include <string>

// Built-in provider that synthesises sensors in memory. Registered by
// PhSensorServer at initialize() so graphs that read sensors run on a desktop
// with nothing attached, and so the whole path -- device thread, config merge,
// fan-out, settings mailbox, the conversions downstream -- is testable
// headless.
//
// One device of each shape the server has to carry, so a change that only
// thinks about cameras shows up as a failure here:
//
//   depth0  a depth camera: colour, depth, infrared, accel and gyro, looking
//           at a wall kDepthWall metres away with a sphere swinging in front
//   range0  a single-beam rangefinder
//   lidar0  a planar 360-degree LiDAR in a rectangular room
//
// The scene is a function of the frame number rather than of the clock, so a
// test can know what a pixel holds.
class PH_API PhMockSensorProvider : public PhSensorProvider {
public:
  static constexpr const char *kName = "mock";
  static constexpr const char *kDepthCamera = "depth0";
  static constexpr const char *kRangefinder = "range0";
  static constexpr const char *kLidar = "lidar0";

  // Depth camera defaults, and what its pixels hold away from the sphere.
  static constexpr int kDefaultWidth = 320;
  static constexpr int kDefaultHeight = 240;
  static constexpr int kDefaultFps = 30;
  static constexpr float kDepthWall = 2.0f;
  static constexpr float kFovY = 1.0122f; // 58 degrees, a D435's depth FOV

  // The form PhSensorServer and nodes use ("mock:depth0").
  static std::string qualifiedId(const std::string &localId);

  PhMockSensorProvider();
  ~PhMockSensorProvider() override;

  std::string name() const override;
  std::vector<PhSensorDeviceInfo> listDevices() const override;
  std::unique_ptr<PhSensorDevice> openDevice(const std::string &id) override;

  // ── Simulation hooks (local device ids) ────────────────────────────────
  // Make start() fail, as a device in use by another program does.
  void setStartFails(const std::string &localId, bool fails);
  // How many times the device has been started, and with what last: lets a
  // test see a reconfiguration happen (or not).
  int startCount(const std::string &localId) const;
  PhSensorConfig lastConfig(const std::string &localId) const;

  // Shared device state, referenced by the handles this provider hands out.
  // Public so those handles can hold it; opaque (defined in the .cpp).
  struct State;

private:
  std::shared_ptr<State> _state;
};
