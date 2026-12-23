#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// How well the show keeps up, for a graph to act on: fewer particles as a
// scene runs short of time, a message to whoever looks after the machine as
// its memory fills. The scene the node is in, or another that is open; what is
// of the whole program is the same for all.
//
// New numbers come twice a second.
class PH_API PhPerformanceNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPerformanceNode();
  ~PhPerformanceNode() override;

  // Empty: the one the node is in.
  const std::string &sceneId() const;
  void setSceneId(const std::string &id);
  std::string sceneOptions() const;

  void process() override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void set(const char *output, double value);
};
