#pragma once

#include <device/sensor/PhSensor.hpp>
#include <resource/device/PhDeviceResource.hpp>
#include "PhDmxPackets.hpp"

#include <memory>
#include <string>

class PhNetworkServer;

// A universe as it is now, each time a source of it is heard, and once more as
// the last one goes silent.
struct PhDmxFrame {
  static constexpr const char *kKind = "Dmx";
  PhSensorStamp stamp;
  int universe = 0;
  PhDmxUniverse levels{};
  bool live = false; // a source sends it
};
PhSensorFields phSensorFields(const PhDmxFrame &frame);

using PhDmxSensor = PhSensorOf<PhDmxFrame>;

// A lighting console on the network, as a device: DMX received as sACN (E1.31)
// or Art-Net. Each universe it listens to is a sensor, "Universe 1", with what
// all who send it have (PhDmxMerger).
//
// Art-Net's port is shared with the project's other assets that listen there
// (Art-Net Timecode), and consoles that ask who is there are answered, since
// many send only to who does.
class PhDmxInputResource : public PhDeviceResource {
public:
  struct Impl; // opaque, defined in the .cpp

private:
  std::shared_ptr<Impl> _impl;

public:
  PhDmxInputResource();
  ~PhDmxInputResource() override;

  PhDmxProtocol protocol() const;
  void setProtocol(PhDmxProtocol protocol);

  // "1-4, 7".
  std::string universes() const;
  void setUniverses(const std::string &universes);

  // This computer's address on the lighting network, when it is on several.
  std::string localAddress() const;
  void setLocalAddress(const std::string &address);

  // Whether a universe nobody sends any more stays as it was; else it goes to
  // 0.
  bool holdLast() const;
  void setHoldLast(bool hold);

  // One channel now, 0 to 1, for scripts and agents. NaN before its universe
  // was heard, or when it is none of these.
  float channel(int universe, int address) const;

  static std::string sensorNameOf(int universe);

  // For a test: the port in place of the protocol's (0 is the protocol's),
  // and the server in place of the engine's.
  void setPort(int port);
  void setNetworkServer(PhNetworkServer *server);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;

private:
  void rebuild();
};
