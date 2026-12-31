#pragma once

#include "core/PhBreakPattern.hpp"
#include "math/PhExpression.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Modifiers that give a mesh other triangles (PhMeshRebuild).

// Leaves what lies between two planes, and closes it there: a model cut open,
// or one that comes up from the floor.
class PH_API PhMeshCutComponent3d : public PhMeshModifierComponent3d {
public:
  const PhVector3f &direction() const { return _direction; }
  void setDirection(const PhVector3f &direction) {
    change(_direction, direction, "direction");
  }
  float from() const { return _from; }
  void setFrom(float share);
  float to() const { return _to; }
  void setTo(float share);
  bool closes() const { return _closes; }
  void setCloses(bool close) { change(_closes, close, "close"); }
  int faceSlot() const { return _faceSlot; }
  void setFaceSlot(int slot);

protected:
  Mesh modify(const Mesh &mesh) override;

private:
  PhVector3f _direction = PhVector3f(0.0f, 1.0f, 0.0f);
  float _from = 0.0f;
  float _to = 0.5f;
  bool _closes = true;
  int _faceSlot = 0;
};

// Broken into pieces, which still stand where they were. Mesh Copies makes each
// of them one of its own (PhMeshCopyLayout::Pieces), for effectors to move and
// physics to throw about.
class PH_API PhMeshFractureComponent3d : public PhMeshModifierComponent3d {
public:
  static constexpr int MostPieces = 2000;

  const PhBreakPattern &pattern() const { return _pattern; }
  template <typename V>
  void changePattern(V PhBreakPattern::*member, V value, const char *property) {
    change(_pattern.*member, std::move(value), property);
  }
  float gap() const { return _gap; }
  void setGap(float metres);
  float rough() const { return _rough; }
  void setRough(float metres);
  int faceSlot() const { return _faceSlot; }
  void setFaceSlot(int slot);

protected:
  Mesh modify(const Mesh &mesh) override;
  bool takesApart() const override { return true; }
  std::shared_ptr<const Pieces> pieces() override;
  void onUnload() override;

private:
  PhBreakPattern _pattern;
  float _gap = 0.0f;
  float _rough = 0.0f;
  int _faceSlot = 0;
  std::vector<Mesh> _pieces;
  std::shared_ptr<const Pieces> _apart; // of those, once asked for
};

// Which triangles go as one.
enum class PhMeshFaces : uint8_t {
  Triangles, // each by itself
  Flat,      // those that bend less than an angle against one another
};

// Pushes the faces out of the mesh, on sides of their own: panels, spikes, a
// city out of a grid. How far each goes is weighed by a Mesh Weight before it.
class PH_API PhMeshExtrudeComponent3d : public PhMeshModifierComponent3d {
public:
  PhMeshFaces faces() const { return _faces; }
  void setFaces(PhMeshFaces faces) { change(_faces, faces, "faces"); }
  float within() const { return _within; }
  void setWithin(float degrees);
  float distance() const { return _distance; }
  void setDistance(float metres) { change(_distance, metres, "distance"); }
  float inset() const { return _inset; }
  void setInset(float share);
  float share() const { return _share; }
  void setShare(float share);
  float spread() const { return _spread; }
  void setSpread(float share);
  int seed() const { return _seed; }
  void setSeed(int seed) { change(_seed, seed, "seed"); }
  int sideSlot() const { return _sideSlot; }
  void setSideSlot(int slot);

protected:
  Mesh modify(const Mesh &mesh) override;
  bool heedsWeights() const override { return true; }

private:
  PhMeshFaces _faces = PhMeshFaces::Flat;
  float _within = 1.0f;
  float _distance = 0.1f;
  float _inset = 0.0f;
  float _share = 1.0f;
  float _spread = 0.0f;
  int _seed = 0;
  int _sideSlot = 0;
};

// Takes the edges off the mesh, straight or rounded, so that they catch the
// light. How much of each goes is weighed by a Mesh Weight before it.
class PH_API PhMeshBevelComponent3d : public PhMeshModifierComponent3d {
public:
  float width() const { return _width; }
  void setWidth(float metres);
  int steps() const { return _steps; }
  void setSteps(int steps);
  float over() const { return _over; }
  void setOver(float degrees);
  int edgeSlot() const { return _edgeSlot; }
  void setEdgeSlot(int slot);

protected:
  Mesh modify(const Mesh &mesh) override;
  bool heedsWeights() const override { return true; }

private:
  float _width = 0.05f;
  int _steps = 3;
  float _over = 30.0f;
  int _edgeSlot = 0;
};

// The mesh and its image in a plane, as one.
class PH_API PhMeshMirrorComponent3d : public PhMeshModifierComponent3d {
public:
  PhMeshDeformAxis axis() const { return _axis; }
  void setAxis(PhMeshDeformAxis axis) { change(_axis, axis, "axis"); }
  float at() const { return _at; }
  void setAt(float metres) { change(_at, metres, "at"); }
  bool cut() const { return _cut; }
  void setCut(bool cut) { change(_cut, cut, "cut"); }
  bool below() const { return _below; }
  void setBelow(bool below) { change(_below, below, "below"); }

protected:
  Mesh modify(const Mesh &mesh) override;

private:
  PhMeshDeformAxis _axis = PhMeshDeformAxis::X;
  float _at = 0.0f;
  bool _cut = true;
  bool _below = false;
};

// Puts a face over each hole, as a scan has them.
class PH_API PhMeshCloseHolesComponent3d : public PhMeshModifierComponent3d {
public:
  int mostEdges() const { return _mostEdges; }
  void setMostEdges(int edges);

protected:
  Mesh modify(const Mesh &mesh) override;

private:
  int _mostEdges = 0;
};

// Triangles of one size all over, and parts that go through one another as one.
class PH_API PhMeshRemeshComponent3d : public PhMeshModifierComponent3d {
public:
  float cell() const { return _cell; }
  void setCell(float metres);
  float grow() const { return _grow; }
  void setGrow(float metres);

protected:
  Mesh modify(const Mesh &mesh) override;

private:
  float _cell = 0.05f;
  float _grow = 0.0f;
};

// One that makes something of the meshes of the nodes right under its own, and
// of its own node's where there is one. They are drawn here and not there.
class PH_API PhMeshPartsComponent3d : public PhMeshModifierComponent3d {
public:
  bool ownSlots() const { return _ownSlots; }
  void setOwnSlots(bool own) { change(_ownSlots, own, "ownSlots"); }

  // Whether the mesh of this node is drawn as a part of the one above it.
  static bool takes(const PhNode3d &node);

protected:
  struct Part {
    Mesh mesh;
    PhMatrix4f place;
    std::string name; // of its node
    bool operator==(const Part &) const = default;
  };
  bool lookAround() override;
  bool needsMesh() const override { return false; }
  bool takesMesh() const override { return true; }
  // Whether those under it are drawn as well.
  virtual bool leavesParts() const { return false; }

  const std::vector<Part> &partsUnder() const { return _parts; }
  // What is added to the material slots of each, this node's own mesh first.
  std::vector<uint32_t> slotsOf(const std::vector<Part> &parts) const;

private:
  bool _ownSlots = false;
  std::vector<Part> _parts;
};

// All of them as one, for what comes after it to work on.
class PH_API PhMeshJoinComponent3d : public PhMeshPartsComponent3d {
protected:
  Mesh modify(const Mesh &mesh) override;
};

enum class PhMeshBooleanOperation { Union, Subtract, Intersect };

// All of them as solids: put together, those under it taken out of this one's,
// or what they have in common.
class PH_API PhMeshBooleanComponent3d : public PhMeshPartsComponent3d {
public:
  PhMeshBooleanComponent3d();
  ~PhMeshBooleanComponent3d() override;

  PhMeshBooleanOperation operation() const { return _operation; }
  void setOperation(PhMeshBooleanOperation operation) {
    change(_operation, operation, "operation");
  }
  bool showsParts() const { return _showsParts; }
  void setShowsParts(bool show) { change(_showsParts, show, "showParts"); }

protected:
  Mesh modify(const Mesh &mesh) override;
  bool leavesParts() const override { return _showsParts; }
  void onUnload() override;

private:
  struct Ready;
  PhMeshBooleanOperation _operation = PhMeshBooleanOperation::Subtract;
  bool _showsParts = false;
  std::vector<Ready> _ready; // as many as there were parts
};

// The surface where a formula of x, y and z is 0, and solid where it is more.
class PH_API PhFormulaSurfaceComponent3d : public PhMeshModifierComponent3d {
public:
  PhFormulaSurfaceComponent3d();

  const std::string &formula() const { return _formula; }
  void setFormula(const std::string &formula);
  const PhVector3f &size() const { return _size; }
  void setSize(const PhVector3f &metres);
  float cell() const { return _cell; }
  void setCell(float metres);
  // Numbers for the formula to use, that can be moved while it stays.
  float a() const { return _values[0]; }
  void setA(float value) { setValue(0, value, "a"); }
  float b() const { return _values[1]; }
  void setB(float value) { setValue(1, value, "b"); }
  float c() const { return _values[2]; }
  void setC(float value) { setValue(2, value, "c"); }
  float d() const { return _values[3]; }
  void setD(float value) { setValue(3, value, "d"); }

  bool hasLiveContent() const override;

protected:
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;
  bool needsMesh() const override { return false; }

private:
  void read();
  void setValue(size_t which, float value, const char *property);
  bool usesTime() const;

  std::string _formula;
  PhExpression _expression;
  std::string _why; // it cannot be read
  PhVector3f _size = PhVector3f(2.0f, 2.0f, 2.0f);
  float _cell = 0.05f;
  std::array<float, 4> _values{1.0f, 0.0f, 0.0f, 0.0f};
  double _time = 0.0;
};

enum class PhMeshLayoutKind { Flat, Box, Cylinder, Sphere };

// How a picture lies on the mesh, anew: what Remesh, Metaballs and a scan leave
// has no texture coordinates to speak of.
class PH_API PhMeshLayoutComponent3d : public PhMeshModifierComponent3d {
public:
  PhMeshLayoutKind kind() const { return _kind; }
  void setKind(PhMeshLayoutKind kind);
  PhMeshDeformAxis axis() const { return _axis; }
  void setAxis(PhMeshDeformAxis axis) { change(_axis, axis, "axis"); }
  bool hasAxis() const { return _kind != PhMeshLayoutKind::Box; }
  bool fits() const { return _fits; }
  void setFits(bool fit) { change(_fits, fit, "fit"); }
  const PhVector2f &repeat() const { return _repeat; }
  void setRepeat(const PhVector2f &times) { change(_repeat, times, "repeat"); }

protected:
  Mesh modify(const Mesh &mesh) override;

private:
  PhMeshLayoutKind _kind = PhMeshLayoutKind::Box;
  PhMeshDeformAxis _axis = PhMeshDeformAxis::Y;
  bool _fits = true;
  PhVector2f _repeat = PhVector2f(1.0f, 1.0f);
};
