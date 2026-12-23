#pragma once

#include "core/PhColor.hpp"
#include "core/PhDiagnostic.hpp"
#include "graph/PhGraphNode.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhPointOps.hpp"

#include <memory>

// What makes other points of the points that come in, on the GPU. A point
// cloud may come in as well: it is sent there once.
class PH_API PhPointsOperatorNode : public PhGraphNode {
private:
  PhStatus _status;

public:
  PhPointsOperatorNode();
  ~PhPointsOperatorNode() override;

  PhDiagnostic status() const;

  void process() override;

protected:
  // Null when the GPU would not.
  virtual std::shared_ptr<PhGpuPoints> make(const PhGpuPoints &points) = 0;
  // Of what was made, or why nothing was.
  void give(std::shared_ptr<PhGpuPoints> points, bool asked);
};

// Moves, turns and scales points about the origin, and sizes each.
class PH_API PhTransformPointsNode : public PhPointsOperatorNode {
private:
  PhVector3f _translation{0.0f, 0.0f, 0.0f};
  PhVector3f _rotation{0.0f, 0.0f, 0.0f};
  PhVector3f _scale{1.0f, 1.0f, 1.0f};
  float _pointSize = 1.0f;

public:
  PhTransformPointsNode();

  const PhVector3f &translation() const;
  void setTranslation(const PhVector3f &metres);
  const PhVector3f &rotation() const;
  void setRotation(const PhVector3f &degrees);
  const PhVector3f &scale() const;
  void setScale(const PhVector3f &scale);
  float pointSize() const;
  void setPointSize(float times);

protected:
  std::shared_ptr<PhGpuPoints> make(const PhGpuPoints &points) override;
};

// Moves points by noise in space, the same way every time the scene plays:
// those near one another nearly alike.
class PH_API PhNoisePointsNode : public PhPointsOperatorNode {
private:
  PhPointNoise _noise;
  float _speed = 0.5f;
  // How far the noise has gone on, and whether it has since it was drawn from.
  double _gone = 0.0;
  bool _moved = false;

public:
  PhNoisePointsNode();

  PhPointNoiseTarget target() const;
  void setTarget(PhPointNoiseTarget target);
  const PhVector3f &amount() const;
  void setAmount(const PhVector3f &metres);
  float noiseScale() const;
  void setNoiseScale(float metres);
  int octaves() const;
  void setOctaves(int octaves);
  float speed() const;
  void setSpeed(float speed);
  int seed() const;
  void setSeed(int seed);

  bool needsGraphTick() const override;

protected:
  std::shared_ptr<PhGpuPoints> make(const PhGpuPoints &points) override;
  void onStart() override;
  void onUpdate(double deltaTime) override;
};

// Shows only some of the points: those in a box or a sphere, near a colour, of
// an intensity, or a share of all.
class PH_API PhFilterPointsNode : public PhPointsOperatorNode {
private:
  PhPointFilter _filter;

public:
  PhFilterPointsNode();

  PhPointFilterBy by() const;
  void setBy(PhPointFilterBy by);
  const PhVector3f &center() const;
  void setCenter(const PhVector3f &center);
  const PhVector3f &size() const;
  void setSize(const PhVector3f &size);
  float radius() const;
  void setRadius(float radius);
  const PhColor &color() const;
  void setColor(const PhColor &color);
  float tolerance() const;
  void setTolerance(float tolerance);
  const PhVector2f &range() const;
  void setRange(const PhVector2f &range);
  float share() const;
  void setShare(float share);
  int seed() const;
  void setSeed(int seed);
  bool invert() const;
  void setInvert(bool invert);

protected:
  std::shared_ptr<PhGpuPoints> make(const PhGpuPoints &points) override;
};

// Colours points: all alike, or from one colour to another by where they are,
// how fast they go or how intense they are.
class PH_API PhColorPointsNode : public PhPointsOperatorNode {
private:
  PhPointColoring _coloring;

public:
  PhColorPointsNode();

  PhPointColorBy by() const;
  void setBy(PhPointColorBy by);
  const PhColor &color() const;
  void setColor(const PhColor &color);
  const PhColor &colorTo() const;
  void setColorTo(const PhColor &color);
  const PhVector2f &range() const;
  void setRange(const PhVector2f &range);
  const PhVector3f &center() const;
  void setCenter(const PhVector3f &center);
  bool multiply() const;
  void setMultiply(bool multiply);
  float amount() const;
  void setAmount(float amount);

protected:
  std::shared_ptr<PhGpuPoints> make(const PhGpuPoints &points) override;
};

// All the points of several inputs together.
class PH_API PhMergePointsNode : public PhPointsOperatorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  static constexpr int MostPins = 16;

  PhMergePointsNode();
  ~PhMergePointsNode() override;

  int pinCount() const;
  void setPinCount(int count);

  void process() override;

protected:
  std::shared_ptr<PhGpuPoints> make(const PhGpuPoints &points) override;

private:
  void syncPins();
};
