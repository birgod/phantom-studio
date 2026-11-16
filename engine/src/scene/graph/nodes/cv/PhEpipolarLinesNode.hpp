#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <cstdint>
#include <memory>

// Which picture the lines are drawn on: a place in one picture lies on a line
// in the other, and that line is what is drawn.
enum class PhEpipolarSide : uint8_t { First, Second };

// A fundamental matrix shown: on one of the two pictures, for each pair of
// `matches` (rows of x, y, x, y), the line its place in the other picture says
// it lies on, and where it is. When F is right, each dot is on its line; how
// far off it is says how right: `distance` is the mean, in pixels.
class PH_API PhEpipolarLinesNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhEpipolarLinesNode();
  ~PhEpipolarLinesNode() override;

  PhEpipolarSide getSide() const;
  void setSide(PhEpipolarSide side);
  int getMostLines() const;
  void setMostLines(int lines);

  void process() override;
};
