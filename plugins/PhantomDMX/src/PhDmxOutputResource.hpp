#pragma once

#include <core/PhRef.hpp>
#include <resource/device/PhDeviceResource.hpp>
#include "PhDmxFixtures.hpp"
#include "PhDmxPackets.hpp"
#include "PhDmxUsbPro.hpp"

#include <memory>
#include <string>
#include <vector>

class PhDmxGdtfResource;

// A kind of fixture of the list, "@" and its name there: the channels of a mode
// of a GDTF file.
struct PhDmxFixtureType {
  std::string name;
  PhRef<PhDmxGdtfResource> file;
  std::string mode; // empty: its first

  std::string modeOptions() const;
  bool operator==(const PhDmxFixtureType &other) const;
};

// What a rig is told as nothing drives it any more: the last user of the asset
// has gone.
enum class PhDmxOnStop : uint8_t {
  Idle, // every channel as its fixture says it is uncommanded; 0 unless said
  Hold, // the last look
};

// A lighting rig, as a device: DMX sent as sACN (E1.31) or Art-Net to consoles'
// nodes, dimmers and LED controllers on the network, or out of a DMX USB Pro
// on this computer.
//
// Its list of fixtures (PhDmxFixtures.hpp) makes every channel an actuator, a
// Level from 0 to 1 or a Switch, called "<fixture>/<channel>": the Actuator
// nodes, scripts and agents command a light by its name, and only this list
// knows its address. A channel nothing commands, or that was released, is at
// what the list says it is while idle.
//
// Pixels and other blocks of levels that nobody wants to name are written with
// write() (the DMX Send node). A channel of a fixture is the fixture's: what is
// written there does not show.
//
// It may also send on what a source hears or plays: a DMX Input, or a Sensor
// Playback of what one heard. That is under everything else: what is written
// shows over it, and a fixture's channel while something commands it.
//
// It sends while in use (PhDmxTransmitter says when) and says what it sends as
// its status, with what is wrong in the list. A change to the list, the rate or
// the priority goes on air without a gap.
class PhDmxOutputResource : public PhDeviceResource {
public:
  struct Impl; // opaque, defined in the .cpp

private:
  std::shared_ptr<Impl> _impl;

public:
  PhDmxOutputResource();
  ~PhDmxOutputResource() override;

  PhDmxProtocol protocol() const;
  void setProtocol(PhDmxProtocol protocol);

  // Who to send to: an address or a host name. Empty is everyone: multicast
  // for sACN, broadcast for Art-Net.
  std::string host() const;
  void setHost(const std::string &host);

  // This computer's address on the lighting network, when it is on several.
  std::string localAddress() const;
  void setLocalAddress(const std::string &address);

  // Whether it goes over the network, rather than out of a USB interface.
  bool isNetworked() const;

  // Where the USB interface is ("COM3", "/dev/ttyUSB0"), and which of the
  // universes comes out of it: it has one socket.
  std::string serialPort() const;
  void setSerialPort(const std::string &port);
  int universe() const;
  void setUniverse(int universe);

  // The kinds that the list refers to.
  std::vector<PhDmxFixtureType> fixtureTypes() const;
  void setFixtureTypes(const std::vector<PhDmxFixtureType> &types);

  std::string fixtures() const;
  void setFixtures(const std::string &fixtures);

  // Where each fixture ended up, one a line, then what is wrong with the list.
  std::string patch() const;

  // Frames per second at most, 1 to 44: DMX itself has no more.
  float rate() const;
  void setRate(float rate);

  // sACN's, 0 to 200: of two sources, the higher is followed.
  int priority() const;
  void setPriority(int priority);

  PhDmxOnStop onStop() const;
  void setOnStop(PhDmxOnStop onStop);

  // Whose universes are sent on, by their numbers. In use while this is.
  PhRef<PhSensorSourceResource> source() const;
  void setSource(PhRef<PhSensorSourceResource> source);

  // Levels as they are, from `address` (1 to 512) of a universe on; what would
  // reach past its end is left out. They stay until they are cleared. From any
  // thread.
  void write(int universe, int address, const std::vector<uint8_t> &levels);
  // Back to 0, and a universe that has nothing else in it is no longer sent.
  void clear(int universe, int address, int count);
  // One of them, 0 to 1, for scripts and agents. False when there is no such
  // channel.
  bool setChannel(int universe, int address, float level);
  // All that was written.
  void clearChannels();

  // What is sent now, before it is a packet. For whoever shows or checks it.
  PhDmxLevels levels() const;

  // The UDP port to send to in place of the protocol's; 0 is the protocol's.
  // For a test.
  void setPort(int port);
  // What opens the USB interface in place of the system's serial ports. For a
  // test.
  void setUsbOpener(PhDmxUsbPro::Opener opener);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  void onDisable() override;

private:
  std::unique_ptr<Driver> openUsb(std::string &why);
  std::optional<PhDmxFixtureChannels> channelsOf(const std::string &type,
                                                 std::string &why) const;
  void letGoOfTypes();
  void rebuild();
};
