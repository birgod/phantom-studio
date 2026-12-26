#pragma once

#include <core/PhRef.hpp>
#include <graph/PhGraphNode.hpp>

#include <memory>
#include <string>

class PhRttrpmReceiverResource;

// One of those an RTTrPM Receiver hears of, by name: where it is, in metres,
// how it is turned, in degrees as the property panel shows them, how fast it
// moves, in metres a second, and the zones it is in, comma separated. While it
// is not tracked they stay as they last were, but that it stands still. "found"
// and "lost" fire as it comes and goes, "entered" and "left" as it goes into a
// zone and out of it, with which in "zone".
class PhRttrpmTrackerNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRttrpmTrackerNode();
  ~PhRttrpmTrackerNode() override;

  PhRef<PhRttrpmReceiverResource> receiver() const;
  void setReceiver(PhRef<PhRttrpmReceiverResource> receiver);
  // Unless the "tracker" input says.
  const std::string &tracker() const;
  void setTracker(const std::string &tracker);
  std::string trackerOptions() const;

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
};
