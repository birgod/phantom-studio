#pragma once

#include <resource/device/PhDeviceResource.hpp>

#include <memory>
#include <string>

class PhNetworkServer;

// A VMC performer app (VSeeFace, Warudo, VirtualMotionCapture) as a device:
// its avatar's body as a Skeleton sensor ("Body"), its face as an Expressions
// sensor ("Expressions", for an Expressions component on the avatar's blend
// shapes), and where its head-mounted display, controllers, trackers and
// camera are as a Skeleton of unparented joints ("Trackers"), received as OSC
// on a UDP
// port -- the one the performer sends to (39539, VMC's "Marionette" port,
// unless it was set otherwise). A Retarget component follows it.
//
// Streaming while the performer sends; quiet for two seconds, it is not.
class PhVmcReceiverResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhVmcReceiverResource();
  ~PhVmcReceiverResource() override;

  int getPort() const;
  void setPort(int port);

  // Stand the avatar in a T-pose, then call: its rest becomes that pose. Only
  // for an avatar whose bones are not unturned at rest (VRM 0.x's are).
  void calibrate();

  // Testing: a network server other than the engine's.
  void setNetworkServer(PhNetworkServer *server);

protected:
  // The thread and the silence are the source's: not streaming while no
  // packet has come for two seconds.
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds silenceTimeout() const override;
};
