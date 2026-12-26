#pragma once

#include <resource/device/PhDeviceResource.hpp>
#include "PhRttrpmTracking.hpp"

#include <memory>
#include <optional>
#include <string>

class PhNetworkServer;

// A tracking system that tells where people and things are by RTTrPM, such as
// BlackTrax, as a device. All it tracks is an Objects sensor ("Trackers"), each
// with its name as its label. Those listed in `trackers` are a Pose sensor each
// as well, called as they are written there, for a Tracked Pose component to
// follow; "Anna:2" is a point of one.
//
// The protocol has neither a unit nor axes: what the system was set to is told
// here, and all that comes out is in a scene's own.
//
// One system is followed. With several it is the first heard, unless `server`
// says which; when it goes quiet, whoever is heard next.
class PhRttrpmReceiverResource : public PhDeviceResource {
public:
  struct Impl; // opaque, defined in the .cpp

private:
  std::shared_ptr<Impl> _impl;

public:
  PhRttrpmReceiverResource();
  ~PhRttrpmReceiverResource() override;

  int port() const;
  void setPort(int port);
  // The multicast group it is sent to. Empty: what is sent to this computer.
  std::string group() const;
  void setGroup(const std::string &group);
  // This computer's address on the tracking network, when it is on several.
  std::string localAddress() const;
  void setLocalAddress(const std::string &address);
  // The system's address; empty is the first heard.
  std::string server() const;
  void setServer(const std::string &address);

  PhRttrpmAxes axes() const;
  void setAxes(PhRttrpmAxes axes);
  bool mirrorsX() const;
  void setMirrorsX(bool mirrors);
  bool mirrorsDepth() const;
  void setMirrorsDepth(bool mirrors);
  double scale() const; // metres in one of its units
  void setScale(double scale);

  // One a line, by name.
  std::string trackers() const;
  void setTrackers(const std::string &trackers);
  // Lists those heard now that are not in the list yet.
  void listHeard();

  // One as it is now; nothing while it is not heard of. From any thread.
  std::optional<PhRttrpmTracked> tracker(const std::string &name) const;
  // Those heard, one a line (PhMeta::OptionsMethod), then their points.
  std::string trackerOptions() const;

  // Testing: a network server other than the engine's.
  void setNetworkServer(PhNetworkServer *server);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;

private:
  void rebuild();
};
