#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Chance with a memory. With a seed they give the same each time the graph
// starts; without one (0), something else.

// A number that wanders: with each pulse up to `step` up or down from the last,
// between two others.
class PH_API PhRandomWalkNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRandomWalkNode();
  ~PhRandomWalkNode() override;

  bool whole() const;
  void setWhole(bool whole);
  int seed() const;
  void setSeed(int seed);

  void process() override;

protected:
  void onStart() override;
};

enum class PhPickOrder {
  Any,      // each time any of them
  NotTwice, // any but the last one
  Shuffled, // all of them once, in some order, and then in another
};

// One item of a list, by chance, with each pulse.
class PH_API PhPickNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPickNode();
  ~PhPickNode() override;

  PhPickOrder order() const;
  void setOrder(PhPickOrder order);
  int seed() const;
  void setSeed(int seed);

  void process() override;

protected:
  void onStart() override;
};
