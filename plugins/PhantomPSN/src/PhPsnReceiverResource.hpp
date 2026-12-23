#pragma once

#include <resource/device/PhDeviceResource.hpp>
#include "PhPsnTracking.hpp"

#include <memory>
#include <optional>
#include <string>

class PhNetworkServer;

// A tracking system that tells where people and things are by PosiStageNet, as
// a device. All it tracks is an Objects sensor ("Trackers"): each tracker's
// number as its id and its name as its label. Those listed in `trackers` are a
// Pose sensor each as well, called as they are written there, for a Tracked
// Pose component to follow.
//
// One server is followed. With several on the network it is the first heard,
// unless `server` names one; when it goes quiet, whoever is heard next.
class PhPsnReceiverResource : public PhDeviceResource {
public:
  struct Impl; // opaque, defined in the .cpp

private:
  std::shared_ptr<Impl> _impl;

public:
  PhPsnReceiverResource();
  ~PhPsnReceiverResource() override;

  int port() const;
  void setPort(int port);
  // The multicast group it is sent to. Empty: only what is sent to this
  // computer itself.
  std::string group() const;
  void setGroup(const std::string &group);
  // This computer's address on the tracking network, when it is on several.
  std::string localAddress() const;
  void setLocalAddress(const std::string &address);
  // The system's name or address; empty is the first heard.
  std::string server() const;
  void setServer(const std::string &server);
  // One a line, by its number or its name.
  std::string trackers() const;
  void setTrackers(const std::string &trackers);
  // Lists those heard now that are not in the list yet.
  void listHeard();

  // A tracker as it is now, by its number or its name; nothing while it is not
  // heard of. From any thread.
  std::optional<PhPsnTracked> tracker(const PhPsnTrackerKey &key) const;
  // Those heard, one a line (PhMeta::OptionsMethod): by name, or by number
  // where there is none.
  std::string trackerOptions() const;

  // Testing: a network server other than the engine's.
  void setNetworkServer(PhNetworkServer *server);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;

private:
  void rebuild();
};
