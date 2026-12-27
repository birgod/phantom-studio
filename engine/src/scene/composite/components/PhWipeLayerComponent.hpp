#pragma once

#include "render/PhPictureMix.hpp"
#include "scene/composite/PhLayerComponent.hpp"

/**
 * @brief Has an edge go over a layer that brings it in, or takes it away
 *
 * With all the layers in it as one picture, as a Group (PhGroupLayerComponent)
 * makes it. The edge goes over what there is to be seen of them, from one side
 * of that to the other, and is turned and scaled with the layer. A blur beside
 * it leaves it sharp, and a glow is of what it leaves.
 *
 * A layer may have several, such as one that brings it in and one that takes it
 * away: only what each of them leaves is seen. Of those that are on their way
 * at once the first few count (PhPictureMix::kMostWipes). On a canvas it does
 * nothing.
 */
class PH_API PhWipeLayerComponent : public PhLayerComponent {
public:
  using Kind = PhPictureMix::Wipe::Kind;

  PhWipeLayerComponent();
  ~PhWipeLayerComponent() override;

  void setKind(Kind kind);
  Kind kind() const { return _kind; }
  // 0 is before the edge has begun, and 1 when it has passed all.
  void setProgress(float progress);
  float progress() const { return _progress; }
  // What it has passed is gone, and not there.
  void setLeaving(bool leaving);
  bool leaving() const { return _leaving; }
  // Which way it goes in the layer, or where a Clock begins, in degrees
  // counterclockwise from the right.
  void setAngle(float degrees);
  float angle() const { return _angle; }
  // Over how much of its way the edge fades, 0 to 1.
  void setSoftness(float softness);
  float softness() const { return _softness; }
  // How many edges go at once, each over its part of the way.
  void setBands(int bands);
  int bands() const { return _bands; }
  // What would come last comes first: a circle closes.
  void setReverse(bool reverse);
  bool reverse() const { return _reverse; }

  // For the panel: an Iris has no angle.
  bool hasAngle() const { return _kind != Kind::Iris; }

  // All of the layer is there, or nothing.
  bool leavesAll() const { return _progress == (_leaving ? 0.0f : 1.0f); }
  bool leavesNothing() const { return _progress == (_leaving ? 1.0f : 0.0f); }

  // Where it makes no difference it is not: that costs a picture as large as
  // the canvas.
  bool drawsAsOne() const override;

private:
  Kind _kind = Kind::Straight;
  float _progress = 1.0f;
  float _angle = 0.0f;
  float _softness = 0.0f;
  int _bands = 1;
  bool _leaving = false;
  bool _reverse = false;
};
