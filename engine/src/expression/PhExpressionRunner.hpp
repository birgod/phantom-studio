#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

class PhObject;

// Works out the expressions (PhObjectExpressions) of the objects of one scene,
// or of one graph: once a step, each after those it reads.
//
// Used on the thread those objects are touched on.
class PH_API PhExpressionRunner {
public:
  // The objects now there; asked only when some object has an expression.
  using Objects = std::function<std::vector<PhObject *>()>;

  PhExpressionRunner();
  ~PhExpressionRunner();

  // Playing starts: what is in the properties now is what was set by hand, and
  // time is 0.
  void start(const Objects &objects);
  // Works them out and puts them in the properties, `deltaTime` later.
  void step(const Objects &objects, double deltaTime);
  // Works them out as they are at the start, and changes no property: what the
  // editor shows while nothing plays.
  void preview(const Objects &objects);
  // Playing stops: what was set by hand is back.
  void stop();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
