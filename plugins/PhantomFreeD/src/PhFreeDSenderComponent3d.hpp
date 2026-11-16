#pragma once

#include "core/PhDiagnostic.hpp"
#include <core/PhRef.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include "PhFreeDReceiverResource.hpp"

#include <memory>
#include <string>

class PhNode3d;
class PhSerialServer;

// Sends its node as a FreeD camera: a render engine (Unreal, Viz, Aximmetry)
// following a camera that moves in this scene -- one a Tracked Pose places, an
// animation flies or a PTZ head reports. One D1 message per step, after the
// rest of the scene has moved (IK, tracking), stopped or playing.
//
// The pose is the node's, from Origin (the studio's origin; none: the world),
// put into FreeD's axes as the receiver takes them out: the same scene read
// back gives the same node. Zoom and focus are the rings of the node's camera
// as it looks through them now (a Tracked Lens's included), spread over the
// raw ranges the receiving end expects.
//
// The message goes out from a thread of its own, newest first: a serial write
// that waits for the line does not hold the scene up.
class PhFreeDSenderComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFreeDSenderComponent3d();
  ~PhFreeDSenderComponent3d() override;

  PhFreeDSenderComponent3d(const PhFreeDSenderComponent3d &) = delete;
  PhFreeDSenderComponent3d &
  operator=(const PhFreeDSenderComponent3d &) = delete;

  PhFreeDTransport getTransport() const;
  void setTransport(PhFreeDTransport transport);
  // Where to: a name, an address, or a broadcast address.
  const std::string &getHost() const;
  void setHost(const std::string &host);
  int getPort() const;
  void setPort(int port);
  const std::string &getSerialPort() const;
  void setSerialPort(const std::string &path);
  int getCameraId() const;
  void setCameraId(int id);

  PhRef<PhNode3d> getOrigin() const;
  void setOrigin(PhRef<PhNode3d> origin);

  // The raw value sent at each end of a ring.
  int getZoomWide() const;
  void setZoomWide(int raw);
  int getZoomTele() const;
  void setZoomTele(int raw);
  int getFocusNear() const;
  void setFocusNear(int raw);
  int getFocusFar() const;
  void setFocusFar(int raw);
  bool getIrisInSpare() const;
  void setIrisInSpare(bool inSpare);
  int getIrisOpen() const;
  void setIrisOpen(int raw);
  int getIrisClosed() const;
  void setIrisClosed(int raw);

  PhDiagnostic getStatus() const;

  void lateUpdateContent() override;

  // Every sender stops: the plugin's code is about to go.
  static void stopAll();

  // Testing: a serial server other than the engine's.
  void setSerialServer(PhSerialServer *server);

protected:
  void onLoad() override;
  void onUnload() override;
  void onEnabledChanged(bool enabled) override;
};
