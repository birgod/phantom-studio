#pragma once

#include <core/PhRef.hpp>
#include <scene/graph/PhGraphNode.hpp>

#include <memory>
#include <string>

class PhAxisCameraResource;

// An AXIS camera's events in a graph: camera tampering, a digital input, day
// and night, an autofocus done, the temperature, an application's alarm --
// whatever its topics name (tns1:VideoSource/tnsaxis:Tampering,
// tns1:Device/tnsaxis:IO/Port, or a whole subtree, "tns1:VideoSource//.").
//
// The camera asset gives the address, user and password; it is not opened
// for its picture. Each event comes out on its own step, oldest first, with
// `event` fired: its topic, its source and data (JSON objects), the value of
// its first data item, and `active` when that value is "1" or "true". On
// subscribing the camera sends the state of everything the topics name, then
// each change; a newer state of the same thing waiting to come out takes the
// place of the older one.
class PhAxisEventsNode : public PhGraphNode {
public:
  PhAxisEventsNode();
  ~PhAxisEventsNode() override;

  PhRef<PhAxisCameraResource> getCamera() const;
  void setCamera(PhRef<PhAxisCameraResource> camera);
  // Topic filters, one a line (ONVIF ConcreteSet: "//." takes the subtree).
  const std::string &getTopics() const;
  void setTopics(const std::string &topics);

  void onStart() override;
  void onStop() override;
  void process() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
