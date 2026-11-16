#pragma once

#include <resource/device/PhPtzCameraResource.hpp>

#include <memory>
#include <string>

class PhSerialServer;

// How VISCA travels: over IP as Sony defines it (UDP 52381, with a header and
// a sequence number), or on a serial line (RS-232 / RS-422), bare.
enum class PhViscaTransport { Network, Serial };

// A PTZ camera that speaks VISCA, as a device (see PhPtzCameraResource for
// what it offers). The head is asked where it points, and where its zoom, focus
// and iris are, round after round.
//
// The numbers a head speaks in are its own model's: the defaults are a Sony
// BRC-X400's (51.2 per degree, zoom 0 to 4000h optical, focus F000h near to
// 1000h far, iris 0 closed to 19h open), and a speed in degrees a second is
// sent as the step of its table nearest it.
class PhViscaCameraResource : public PhPtzCameraResource {
public:
  struct Settings;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhViscaCameraResource();
  ~PhViscaCameraResource() override;

  PhViscaTransport getTransport() const;
  void setTransport(PhViscaTransport transport);
  const std::string &getHost() const;
  void setHost(const std::string &host);
  int getPort() const;
  void setPort(int port);
  const std::string &getSerialPort() const;
  void setSerialPort(const std::string &path);
  int getBaud() const;
  void setBaud(int baud);
  // The camera's address on a serial line, 1 to 7. Over IP it is always 1.
  int getAddress() const;
  void setAddress(int address);

  // Position units in a degree; a negative one turns the other way.
  double getPanUnitsPerDegree() const;
  void setPanUnitsPerDegree(double units);
  double getTiltUnitsPerDegree() const;
  void setTiltUnitsPerDegree(double units);
  // The head's own value at each end of a ring: ring position 0 and 1.
  int getZoomWide() const;
  void setZoomWide(int raw);
  int getZoomTele() const;
  void setZoomTele(int raw);
  int getFocusNear() const;
  void setFocusNear(int raw);
  int getFocusFar() const;
  void setFocusFar(int raw);
  int getIrisClosed() const;
  void setIrisClosed(int raw);
  int getIrisOpen() const;
  void setIrisOpen(int raw);

  // Testing: a serial server other than the engine's.
  void setSerialServer(PhSerialServer *server);

protected:
  std::unique_ptr<PhPtzCamera> openCamera(std::string &why) override;
};
