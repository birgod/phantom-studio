#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Fires when a timeline plays through one of its markers: the event hook of a
// timeline -- one chasing timecode among them. `name` picks one marker by
// name; empty, every marker fires it. `marker` says which fired last. For a
// marker with a length `inside` is true while the timeline plays in it, and
// `ended` fires as it no longer does.
//
// A timeline in another scene is read on that scene's thread, a frame late;
// the markers are kept in a log there, so none is missed.
class PH_API PhTimelineMarkerNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTimelineMarkerNode();
  ~PhTimelineMarkerNode() override;

  const std::string &targetId() const;
  void setTargetId(const std::string &id);
  const std::string &markerName() const;
  void setMarkerName(const std::string &name);

  void process() override;

protected:
  void onStart() override;
};
