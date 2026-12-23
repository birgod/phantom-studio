#pragma once

#include <resource/device/PhDeviceResource.hpp>
#include "PhPsn.hpp"

#include <memory>
#include <string>

// Tells a show's other machines where things in Phantom Studio are, by
// PosiStageNet, as a tracking system does: a lighting desk aims its lights at
// them, a sound system pans to them. What it sends is given it: by a PSN
// Tracker component for a node of a scene, by a PSN Send node for numbers in a
// graph. All of them go out together, frame after frame at `rate`, and their
// names once a second.
class PhPsnSenderResource : public PhDeviceResource {
public:
  struct Impl; // opaque, defined in the .cpp

private:
  std::shared_ptr<Impl> _impl;

public:
  PhPsnSenderResource();
  ~PhPsnSenderResource() override;

  // Where to: the multicast group, or one machine's name or address.
  std::string host() const;
  void setHost(const std::string &host);
  int port() const;
  void setPort(int port);
  // This computer's address on the network to send by, when it is on several.
  std::string localAddress() const;
  void setLocalAddress(const std::string &address);
  // What it calls itself. Empty: the asset's name.
  std::string systemName() const;
  void setSystemName(const std::string &name);
  // Frames a second, 1 to 250.
  double rate() const;
  void setRate(double rate);

  // Where `owner`'s tracker is now: sent from here on, until it is removed. How
  // fast it moves is worked out from one call to the next. `owner` is whoever
  // sends it, told apart from others by its address only. False when another
  // sends as that number, whose is sent. From any thread.
  bool setTracker(const void *owner, int id, const std::string &name,
                  const PhVector3f &position, const PhQuaternionf &rotation);
  void removeTracker(const void *owner);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
};
