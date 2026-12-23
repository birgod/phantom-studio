#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Pictures as numbers, for a graph to go by (cv/PhPictureMeasure.hpp).

// How much of a picture is how bright, and what that comes to.
class PH_API PhImageHistogramNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  static constexpr int kMostSteps = 256;

  PhImageHistogramNode();
  ~PhImageHistogramNode() override;

  int steps() const;
  void setSteps(int steps);
  // The levels the steps go from and to.
  double lowest() const;
  void setLowest(double level);
  double highest() const;
  void setHighest(double level);
  double ignored() const;
  void setIgnored(double share);

  void process() override;
};

// How coarse or fine what is in a picture is, and which way it runs.
class PH_API PhImageSpectrumNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageSpectrumNode();
  ~PhImageSpectrumNode() override;

  // Pixels a side; the next smaller power of two is what it comes to.
  int resolution() const;
  void setResolution(int pixels);

  void process() override;
};
