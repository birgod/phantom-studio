#pragma once

#include "graph/PhGraphNode.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Touches a canvas of a composite with what an Object Sensor follows -- the
// fingers a TUIO Receiver hears of, hands a scanner sees before a wall -- as
// fingers on an output window would: each presses what is under it where it
// first is, holds on to that wherever it goes, and lets go when it is gone.
//
// The canvas is the rectangle from `areaMin`, its top-left corner, to
// `areaMax`: 0 to 1 each way unless it is said, as a TUIO Receiver has it.
// One that is first seen beside it presses nothing.
class PH_API PhCanvasTouchNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCanvasTouchNode();
  ~PhCanvasTouchNode() override;

  // The layer that is the canvas.
  const std::string &canvas() const;
  void setCanvas(const std::string &id);
  PhVector2f areaMin() const;
  void setAreaMin(const PhVector2f &corner);
  PhVector2f areaMax() const;
  void setAreaMax(const PhVector2f &corner);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
