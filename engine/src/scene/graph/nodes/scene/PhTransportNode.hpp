#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Drives a player from the graph: a node or component in any open scene, a
// player node in this graph, or a resource -- whatever offers a transport (an
// Audio Player, a Media Player, a Timeline, a Media Texture). Players started
// by one pulse start on one sample (PhGraph::startMoment). Exec pins play
// / pause / stop / restart / cue it, and it reports back whether it plays,
// where it is, and when it ends.
//
// A player in another scene belongs to that scene's thread, so the commands
// are carried there and its state is read back there, a frame late.
class PH_API PhTransportNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTransportNode();
  ~PhTransportNode() override;

  const std::string &targetId() const;
  void setTargetId(const std::string &id);
  // The line of the music a pulse waits for (PhGraphTransportControl).
  const std::string &quantize() const;
  void setQuantize(const std::string &quantize);
  std::string quantizeOptions() const;

  void process() override;

protected:
  void onStart() override;
};
