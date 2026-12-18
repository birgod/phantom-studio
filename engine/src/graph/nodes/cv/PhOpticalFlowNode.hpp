#pragma once

#include "core/PhRef.hpp"
#include "cv/PhOpticalFlow.hpp"
#include "cv/PhOpticalFlowProvider.hpp"
#include "graph/PhAsyncGraphNode.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhResource;

// The flow from the last picture to this one (PhOpticalFlow.hpp): `flow` is
// the flow picture (RG32F, (dx, dy) in its own pixels), `image` the same in
// colour. Pictures one after another (a camera's frames) give a flow each,
// from the second on; `reset` makes the next the first. For a camera, the
// Optical Flow device asset does the same on a thread of its own.
class PH_API PhOpticalFlowNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOpticalFlowNode();
  ~PhOpticalFlowNode() override;

  std::string method() const;
  void setMethod(const std::string &method);
  PhRef<PhResource> model() const;
  void setModel(PhRef<PhResource> model);
  bool methodNeedsModel() const;
  std::string methodChoices() const;
  std::string modelChoices() const;
  PhFlowQuality quality() const;
  void setQuality(PhFlowQuality quality);
  PhFlowModelValues modelValues() const;
  void setModelValues(PhFlowModelValues values);
  int resolution() const;
  void setResolution(int pixels);
  float maxMotion() const;
  void setMaxMotion(float widths);
  PhFlowColours colours() const;
  void setColours(PhFlowColours colours);

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};

// A flow picture in colour: the hue the direction, the strength how far.
class PH_API PhFlowColorizeNode : public PhGraphNode {
private:
  float _maxMotion = 0.02f;
  PhFlowColours _colours = PhFlowColours::Wheel;

public:
  PhFlowColorizeNode();

  // The motion in full colour, in the picture's widths; 0 the largest.
  float maxMotion() const { return _maxMotion; }
  void setMaxMotion(float widths);
  PhFlowColours colours() const { return _colours; }
  void setColours(PhFlowColours colours);

  void process() override;
};

// How a flow picture moves, in the picture's widths (PhFlowMeasure): within
// `region`, and in a grid of `columns` x `rows` cells. `moving` turns on when
// `activity` (the share moving faster than `threshold`) reaches `movingAt`,
// and off when it falls under half of it; `started` and `stopped` pulse then.
class PH_API PhFlowStatsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFlowStatsNode();
  ~PhFlowStatsNode() override;

  float regionX() const;
  void setRegionX(float share);
  float regionY() const;
  void setRegionY(float share);
  float regionWidth() const;
  void setRegionWidth(float share);
  float regionHeight() const;
  void setRegionHeight(float share);
  float threshold() const;
  void setThreshold(float widths);
  float movingAt() const;
  void setMovingAt(float share);
  int columns() const;
  void setColumns(int count);
  int rows() const;
  void setRows(int count);

  void process() override;
  void onStart() override;
};

// Points followed from picture to picture (PhPointTracker): seeded from
// `points` (a tensor of rows, x and y first -- Detect Corners' corners) when
// `seed` pulses, when nothing is followed yet, or when fewer than `minPoints`
// are still found. `points` out is a row a point, as many as seeded: x, y,
// found (1 or 0), and the forward-backward error in pixels.
class PH_API PhTrackPointsNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTrackPointsNode();
  ~PhTrackPointsNode() override;

  std::string method() const;
  void setMethod(const std::string &method);
  PhRef<PhResource> model() const;
  void setModel(PhRef<PhResource> model);
  bool methodNeedsModel() const;
  std::string methodChoices() const;
  std::string modelChoices() const;
  PhFlowQuality quality() const;
  void setQuality(PhFlowQuality quality);
  int window() const;
  void setWindow(int pixels);
  int levels() const;
  void setLevels(int count);
  float maxError() const;
  void setMaxError(float pixels);
  int minPoints() const;
  void setMinPoints(int count);

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
