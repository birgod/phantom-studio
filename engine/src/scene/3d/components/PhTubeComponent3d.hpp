#pragma once

#include "core/PhRef.hpp"
#include "core/PhTubeMesh3d.hpp"
#include "math/PhSplinePath3d.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"

#include <memory>

class PhNode3d;

// A tube round a spline (phTubeMesh), its own node's or another's, as thick at
// each point as that is large. Others that change a mesh can go on from it.
class PH_API PhTubeComponent3d : public PhMeshModifierComponent3d {
public:
  // Empty is this node's own.
  PhRef<PhNode3d> spline() const { return _spline; }
  void setSpline(PhRef<PhNode3d> spline);
  float radius() const { return _tube.radius; }
  void setRadius(float metres);
  int sides() const { return _tube.sides; }
  void setSides(int sides);
  float step() const { return _tube.step; }
  void setStep(float metres);
  float from() const { return _tube.from; }
  void setFrom(float share);
  float to() const { return _tube.to; }
  void setTo(float share);
  bool isCapped() const { return _tube.capped; }
  void setCapped(bool capped) { change(_tube.capped, capped, "capped"); }

protected:
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;
  bool needsMesh() const override { return false; }

private:
  PhRef<PhNode3d> _spline;
  PhTubeShape3d _tube;
  bool _found = false;
  std::shared_ptr<const PhSplinePath3d> _path; // in this node's space
};
