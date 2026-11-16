#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>
#include <string>

class PhNetworkServer;

// Art-Net timecode (OpTimeCode, what lighting consoles send) heard on the
// network, as a device: a Timecode sensor ("Timecode") the same as an LTC
// Reader's, so the timecode nodes and a chasing timeline take either.
//
// A packet says nothing of when it was sent, so its time is its arrival,
// evened out over the stream's rhythm (PhArrivalClock). Its speed is how far
// the labels move between packets. Nothing heard for `freewheel` seconds, or
// one label sent over and over, is the code stopped.
class PH_API PhArtNetTimecodeResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhArtNetTimecodeResource();
  ~PhArtNetTimecodeResource() override;

  int getPort() const;
  void setPort(int port);
  // Which stream to follow when several are sent; -1: any.
  int getStream() const;
  void setStream(int stream);
  double getFreewheel() const;
  void setFreewheel(double seconds);

  std::string getTimecode() const;

  // Testing: a network server other than the engine's.
  void setNetworkServer(PhNetworkServer *server);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
};
