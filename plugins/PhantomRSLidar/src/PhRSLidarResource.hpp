#pragma once

#include <resource/device/PhLidarResource.hpp>

#include <memory>
#include <string>

// A RoboSense LiDAR as a project asset (New Asset > Device > RSLidar). What
// every scanner has is the engine's; here is rs_driver, and what only these
// have.
//
// Points carry the intensity the scanner reports (0-255). "IMU" is there when
// an IMU port is set (Airy, Fairy, E1 ...). Two scanners on one network are
// told apart by their ports, as RoboSense configures them.
class PhRSLidarResource : public PhLidarResource {
public:
  PhRSLidarResource();
  ~PhRSLidarResource() override;

  // Which scanner it is, by rs_driver's name ("RSAIRY", "RSHELIOS", "RSM1").
  // The packets do not say, and each model's are laid out differently. A name
  // that is not one is refused.
  const std::string &model() const;
  void setModel(const std::string &model);
  // The models, "name\tlabel" per line (PhMeta::OptionsMethod).
  std::string modelOptions() const;

  // Network. The local address to listen on (0.0.0.0: every interface), and a
  // multicast group to join when the scanner sends to one.
  const std::string &hostAddress() const;
  void setHostAddress(const std::string &address);
  const std::string &groupAddress() const;
  void setGroupAddress(const std::string &address);

  // Where the scanner sends to: points (MSOP), its calibration and state
  // (DIFOP), and its IMU (0: none). Also what a capture is filtered by.
  int msopPort() const;
  void setMsopPort(int port);
  int difopPort() const;
  void setDifopPort(int port);
  int imuPort() const;
  void setImuPort(int port);

  // Returns weaker than this are dropped (0-255; 0 keeps all). Applies from
  // the next frame, without restarting.
  int minIntensity() const;
  void setMinIntensity(int intensity);
  // Stamp samples with the scanner's clock (set by PTP / GPS on the rig)
  // rather than with when they arrived.
  bool useLidarClock() const;
  void setUseLidarClock(bool enabled);

protected:
  std::unique_ptr<PhLidar> openLidar(const PhLidarConfig &config,
                                     const PhLidarSensors &sensors,
                                     std::string &why) override;
  // rs_driver takes the distances when it starts.
  bool distanceRestarts() const override { return true; }
  // Its own bound: past 10 it plays as fast as it reads.
  float maxCaptureRate() const override { return 10.0f; }

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void configured(const char *property);
};
