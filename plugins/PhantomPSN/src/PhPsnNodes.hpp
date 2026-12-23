#pragma once

#include <core/PhRef.hpp>
#include <graph/PhGraphNode.hpp>

#include <memory>
#include <string>

class PhPsnReceiverResource;
class PhPsnSenderResource;

// One tracker of a PSN Receiver, by its number or its name: where it is, in
// metres, how it is turned, in degrees as the property panel shows them, and
// how fast it moves, in metres a second. While it is not tracked they stay as
// they last were. "found" and "lost" fire as it comes and goes.
class PhPsnTrackerNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPsnTrackerNode();
  ~PhPsnTrackerNode() override;

  PhRef<PhPsnReceiverResource> receiver() const;
  void setReceiver(PhRef<PhPsnReceiverResource> receiver);
  // Unless the "tracker" input says.
  const std::string &tracker() const;
  void setTracker(const std::string &tracker);
  std::string trackerOptions() const;

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
};

// Sends a place worked out in a graph as a tracker of a PSN Sender, while the
// graph runs and something is wired to "position". A node of a scene is better
// sent by a PSN Tracker component on it.
class PhPsnSendNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPsnSendNode();
  ~PhPsnSendNode() override;

  PhRef<PhPsnSenderResource> sender() const;
  void setSender(PhRef<PhPsnSenderResource> sender);
  int trackerId() const;
  void setTrackerId(int id);
  // Empty: this node's name.
  const std::string &trackerName() const;
  void setTrackerName(const std::string &name);

  void process() override;
  void onStop() override;
  bool needsGraphTick() const override;

private:
  void withdraw();
};
