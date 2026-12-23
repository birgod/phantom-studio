#pragma once

#include <core/PhRef.hpp>
#include <graph/PhGraphNode.hpp>

#include <memory>
#include <string>

class PhPjLinkResource;

// A projector in a graph. "turnOn", "turnOff" and "select" are done when they
// fire; "videoMute", "audioMute" and "freeze" are values, sent when the graph
// starts and as they change, and left alone while nothing is wired to them.
//
// "turnedOn" and "turnedOff" fire once the projector says that it is, however
// it came to be: not at the start, for what it already was.
class PhPjLinkNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPjLinkNode();
  ~PhPjLinkNode() override;

  PhRef<PhPjLinkResource> projector() const;
  void setProjector(PhRef<PhPjLinkResource> projector);
  // What "select" shows, unless the "source" input says.
  const std::string &source() const;
  void setSource(const std::string &source);
  std::string sourceOptions() const;

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
};
