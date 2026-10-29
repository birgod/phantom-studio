#pragma once

#include <PhDeviceResource.hpp>
#include <cstdint>
#include <memory>
#include <string>

// Where the packets come from. Stored in assets by name.
enum class PhRSLidarInput : uint8_t {
  Network, // the scanner itself, over UDP
  Capture, // a packet capture (.pcap) recorded from one, replayed
};

// A RoboSense LiDAR as a project asset (New Asset > Device > RSLidar).
// Its settings are this scanner's, as properties; what it measures goes out
// through the engine's sensor interfaces, so the Point Cloud Sensor node, the
// 3D Sensor component and everything else that reads a sensor work with it
// unchanged.
//
// Sensors:
//   "Points"  the returns of one revolution (or one MEMS frame), in the
//             scanner's frame -- x forward, y left, z up -- with the intensity
//             the scanner reports (0-255)
//   "IMU"     acceleration and angular velocity, when an IMU port is set
//             (Airy, Fairy, E1 ...)
//
// A scanner says nothing until it is asked about: it streams to whatever
// address it was configured with, so there is nothing to enumerate. This one
// listens on its ports while anything uses the asset; a capture is replayed
// at its recorded pace, again from the start when it ends. Two scanners on one
// network are told apart by their ports, as RoboSense configures them.
class PhRSLidarResource : public PhDeviceResource {
public:
  // The driver and its settings. Public so the module's registry of running
  // drivers (stopAll) can hold it; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhRSLidarResource();
  ~PhRSLidarResource() override;

  // Which scanner it is, by rs_driver's name ("RSAIRY", "RSHELIOS", "RSM1").
  // The packets do not say, and each model's are laid out differently. A name
  // that is not one is refused.
  const std::string &getModel() const;
  void setModel(const std::string &model);
  // The models, "name\tlabel" per line (options_method).
  std::string modelChoices() const;

  PhRSLidarInput getInput() const;
  void setInput(PhRSLidarInput input);

  // Network. The local address to listen on (0.0.0.0: every interface), and a
  // multicast group to join when the scanner sends to one.
  const std::string &getHostAddress() const;
  void setHostAddress(const std::string &address);
  const std::string &getGroupAddress() const;
  void setGroupAddress(const std::string &address);

  // Where the scanner sends to: points (MSOP), its calibration and state
  // (DIFOP), and its IMU (0: none). Also what a capture is filtered by.
  int getMsopPort() const;
  void setMsopPort(int port);
  int getDifopPort() const;
  void setDifopPort(int port);
  int getImuPort() const;
  void setImuPort(int port);

  // Capture. The file, whether it plays again from the start when it ends, and
  // how fast (1 is as recorded, up to 10).
  const std::string &getCapturePath() const;
  void setCapturePath(const std::string &path);
  bool getCaptureRepeat() const;
  void setCaptureRepeat(bool repeat);
  float getCaptureRate() const;
  void setCaptureRate(float rate);

  // Returns closer or further than these are dropped, in metres. 0 is the
  // scanner's own range.
  float getMinDistance() const;
  void setMinDistance(float metres);
  float getMaxDistance() const;
  void setMaxDistance(float metres);
  // Returns weaker than this are dropped (0-255; 0 keeps all). Applies from
  // the next frame, without restarting.
  int getMinIntensity() const;
  void setMinIntensity(int intensity);
  // Stamp samples with the scanner's clock (set by PTP / GPS on the rig)
  // rather than with when they arrived.
  bool getUseLidarClock() const;
  void setUseLidarClock(bool enabled);

  // What the scanner says it is, once it has been heard from: its serial
  // number, as hex. Empty until then.
  std::string getSerialNumber() const;

  // Stop every scanner this module is driving. Called by the plugin before it
  // is unloaded: the drivers' threads run this module's code.
  static void stopAll();

protected:
  void onEnable() override;
  void onDisable() override;

private:
  void declareSensors();
  void configured(const char *property, bool redeclare);
};
