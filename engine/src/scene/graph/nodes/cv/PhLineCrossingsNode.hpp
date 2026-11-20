#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// What a Counting Line in a 2D scene counts (PhCountingLineComponent2d), each
// crossing on its own: `crossed` and `forward` or `backward` fire once for it,
// with `event` ("enter" / "exit": the line's names for the two ways), `label`
// (its class) and `id` (its track's). Several in one frame come out in the
// frames after, none lost and none twice -- a crossing is known by its number.
// What was counted before this graph started is not passed on.
//
// `line` names the Counting Line component, or the node it is on.
// `forwardCount` and `backwardCount` are its totals.
//
// For the web page of a parking lot: `crossed` to HTTP Request's `trigger`,
// `event` and `label` through Format Text into its `url`.
class PH_API PhLineCrossingsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLineCrossingsNode();
  ~PhLineCrossingsNode() override;

  const std::string &getLine() const;
  void setLine(const std::string &id);

  void process() override;

protected:
  void onStart() override;
};
