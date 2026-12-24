#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>
#include <string>

class PhNetworkServer;

// What touch frames, camera trackers and tables with markers send by TUIO 1.1,
// as a device with two Objects sensors: "Touches" (fingers, and blobs with
// their size) and "Markers", each with its number as its label and its turn.
// Every one has an id of its own among all the trackers heard.
//
// A surface has no size in TUIO, so it is laid on the rectangle from `areaMin`,
// its top-left corner, to `areaMax`: 0 to 1 each way unless it is said, which
// is what Canvas Touch takes.
class PH_API PhTuioReceiverResource : public PhDeviceResource {
public:
  struct Impl; // opaque, defined in the .cpp

private:
  std::shared_ptr<Impl> _impl;

public:
  PhTuioReceiverResource();
  ~PhTuioReceiverResource() override;

  int port() const;
  void setPort(int port);
  // "name@address" as the tracker calls itself, or either; empty is everybody.
  std::string source() const;
  void setSource(const std::string &source);
  PhVector2f areaMin() const;
  void setAreaMin(const PhVector2f &corner);
  PhVector2f areaMax() const;
  void setAreaMax(const PhVector2f &corner);
  // Seconds without a packet after which a tracker's things are gone; 0: they
  // stay until it says so.
  double timeout() const;
  void setTimeout(double seconds);

  // Testing: a network server other than the engine's.
  void setNetworkServer(PhNetworkServer *server);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
};
