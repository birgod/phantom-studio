#pragma once

#include "core/PhLatheMesh3d.hpp"
#include "core/PhRef.hpp"
#include "math/PhSplinePath3d.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"

#include <memory>
#include <vector>

class PhNode3d;

// Meshes made of a spline: its own node's, or another's.

// What a spline goes round, given a thickness: its points as they are seen from
// the front (looking along +Z), however deep they lie. Splines on nodes right
// under the spline's are drawn with it, and where one lies over another is a
// hole. With a line width it is the line itself that is given one.
//
// The faces have the renderer's first material and the sides its second, or
// everything the one there is.
class PH_API PhExtrudeComponent3d : public PhMeshModifierComponent3d {
public:
  // Empty is this node's own.
  PhRef<PhNode3d> spline() const { return _spline; }
  void setSpline(PhRef<PhNode3d> spline);
  float depth() const { return _depth; }
  void setDepth(float metres);
  float lineWidth() const { return _lineWidth; }
  void setLineWidth(float metres);
  float bevel() const { return _bevel; }
  void setBevel(float metres);
  bool bevelled() const { return _bevel > 0.0f; }
  int bevelSteps() const { return _bevelSteps; }
  void setBevelSteps(int steps);

protected:
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;
  bool needsMesh() const override { return false; }

private:
  PhRef<PhNode3d> _spline;
  float _depth = 0.2f;
  float _lineWidth = 0.0f;
  float _bevel = 0.0f;
  int _bevelSteps = 3;

  bool _found = false, _chosen = false;
  bool _ownSides = false; // the renderer has a material for them
  std::vector<std::shared_ptr<const PhSplinePath3d>> _paths; // in this space
};

// A spline turned round this node's Y axis (phLatheMesh): bottles, bowls,
// columns.
//
// Its cut faces have the renderer's second material, or the one there is.
class PH_API PhLatheComponent3d : public PhMeshModifierComponent3d {
public:
  // Empty is this node's own.
  PhRef<PhNode3d> spline() const { return _spline; }
  void setSpline(PhRef<PhNode3d> spline);
  float turn() const { return _lathe.turn; }
  void setTurn(float degrees);
  float start() const { return _lathe.start; }
  void setStart(float degrees) { change(_lathe.start, degrees, "start"); }
  int sides() const { return _lathe.sides; }
  void setSides(int sides);
  float step() const { return _lathe.step; }
  void setStep(float metres);
  bool isSolid() const { return _lathe.solid; }
  void setSolid(bool solid) { change(_lathe.solid, solid, "solid"); }

protected:
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;
  bool needsMesh() const override { return false; }

private:
  PhRef<PhNode3d> _spline;
  PhLatheShape3d _lathe;
  bool _found = false, _chosen = false;
  bool _ownCuts = false; // the renderer has a material for them
  std::shared_ptr<const PhSplinePath3d> _path; // in this node's space
};
