#pragma once

#include "core/PhDiagnostic.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhNode3d;

// Shows its node and what is under it at some distances only: a tree up close
// and a picture of it further off, or a pebble that nobody sees from afar.
//
// Each camera goes by its own distance, from where it stands to the origin of
// the node: two at the same place, one of which ends where the other begins,
// are never seen together, nor is there ever neither. One within another shows
// where both do.
//
// Only what is drawn, and what is clicked on in a picture. All of it does what
// it did before -- bodies, scripts, sounds --, or a show would go by who looks.
// A shadow, which all cameras share, falls while one of them sees what casts
// it.
class PH_API PhVisibleRangeComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVisibleRangeComponent3d();
  ~PhVisibleRangeComponent3d() override;

  PhVisibleRangeComponent3d(const PhVisibleRangeComponent3d &) = delete;
  PhVisibleRangeComponent3d &
  operator=(const PhVisibleRangeComponent3d &) = delete;

  // Metres; seen from there on.
  float from() const;
  void setFrom(float metres);
  // And up to there, where it is no longer; 0 is without end.
  float to() const;
  void setTo(float metres);

  bool shows(float distance) const;
  // Whether the one on `node`, if there is one, shows it to an eye there. ⚠️
  // Those further up have a say, too.
  static bool shows(const PhNode3d &node, const PhVector3f &eye);

  PhDiagnostic status() const;

  bool drawsInPass(PhRender3dPass pass) const override { return false; }
  // Where it begins and ends, when it is selected.
  void renderGizmo(const PhEditorDrawContext &context) override;
};
