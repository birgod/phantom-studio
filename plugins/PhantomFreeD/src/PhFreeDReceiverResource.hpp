#pragma once

#include <resource/device/PhDeviceResource.hpp>

#include <memory>
#include <string>

class PhNetworkServer;
class PhSerialServer;

// How FreeD travels: UDP, or the RS-422 line the operators guide defines
// (38400 baud, 8 data bits, odd parity, one stop bit).
enum class PhFreeDTransport { Network, Serial };

// A tracked camera sending FreeD over UDP or a serial line, as a device: where
// it is as a Pose sensor ("Pose"), and its lens as a LensEncoder sensor
// ("Lens"). A Tracked Pose component on a node follows the first and a Tracked
// Lens beside a camera the second.
//
// The message says nothing of when it was taken, so its time is its arrival,
// evened out over the stream's rhythm (PhArrivalClock).
//
// Zoom and focus come in the encoder's own units. The device maps them to the
// ring positions a Lens asset is measured at: from the raw values at each end
// of the ring, which the mark actions take from wherever the rings are now.
//
// The serial line is read as the head streams it; polling it with D0 is not
// done.
//
// Streaming while the camera sends; quiet for two seconds, it is not.
class PhFreeDReceiverResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhFreeDReceiverResource();
  ~PhFreeDReceiverResource() override;

  PhFreeDTransport getTransport() const;
  void setTransport(PhFreeDTransport transport);
  int getPort() const;
  void setPort(int port);
  std::string getSerialPort() const;
  void setSerialPort(const std::string &path);
  // Which camera on the port to follow. 255, FreeD's own "any": the first
  // heard.
  int getCameraId() const;
  void setCameraId(int id);

  // The raw value at each end of a ring: a range may run either way.
  int getZoomWide() const;
  void setZoomWide(int raw);
  int getZoomTele() const;
  void setZoomTele(int raw);
  int getFocusNear() const;
  void setFocusNear(int raw);
  int getFocusFar() const;
  void setFocusFar(int raw);
  // Whether the message's spare field carries the iris, as some senders' does.
  bool getIrisInSpare() const;
  void setIrisInSpare(bool inSpare);
  int getIrisOpen() const;
  void setIrisOpen(int raw);
  int getIrisClosed() const;
  void setIrisClosed(int raw);

  // Where the rings are now, in the encoder's units.
  int getRawZoom() const;
  int getRawFocus() const;
  int getRawSpare() const;
  // Takes where the ring is now as that end of it.
  void markZoomWide();
  void markZoomTele();
  void markFocusNear();
  void markFocusFar();

  // Testing: a network server other than the engine's.
  void setNetworkServer(PhNetworkServer *server);
  void setSerialServer(PhSerialServer *server);

protected:
  // The thread and the retries are the device's (PhDeviceResource). It is not
  // streaming while no packet has come for two seconds.
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds silenceTimeout() const override;
};
