#pragma once

#include "graph/nodes/geometry/PhGeometryNode.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <algorithm>
#include <string>
#include <vector>

// ── To start from ────────────────────────────────────────────────────────────

// The mesh the graph is used on: the one of the Mesh beside a Geometry Graph
// component, as whatever is listed before that left it.
class PH_API PhGeometryMeshNode : public PhGeometryNode {
public:
  PhGeometryMeshNode();
  bool joinsFlat() const { return _joinsFlat; }
  void setJoinsFlat(bool joins) { change(_joinsFlat, joins, "joinFlat"); }

  Geometry make(PhGeometryMaking &making) const override;
  bool readsMesh() const override { return true; }

private:
  bool _joinsFlat = true;
};

enum class PhGeometryShape : uint8_t {
  Box,
  Sphere,
  Cylinder,
  Cone,
  Torus,
  Capsule,
  Grid,
  Circle,
  Line,
};

class PH_API PhGeometryShapeNode : public PhGeometryNode {
public:
  PhGeometryShapeNode();
  PhGeometryShape shape() const { return _shape; }
  void setShape(PhGeometryShape shape);
  const PhVector3f &size() const { return _size; }
  void setSize(const PhVector3f &size) { change(_size, size, "size"); }
  float radius() const { return _radius; }
  void setRadius(float metres);
  float height() const { return _height; }
  void setHeight(float metres) { change(_height, metres, "height"); }
  float tube() const { return _tube; }
  void setTube(float metres);
  int segments() const { return _segments; }
  void setSegments(int count);
  int rows() const { return _rows; }
  void setRows(int count);
  bool closedLine() const { return _closedLine; }
  void setClosedLine(bool isLine) { change(_closedLine, isLine, "closedLine"); }

  // Which of them there are, for the panel.
  bool hasSize() const;
  bool hasRadius() const;
  bool hasHeight() const;
  bool hasSegments() const;
  bool hasRows() const;

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhGeometryShape _shape = PhGeometryShape::Box;
  PhVector3f _size{1.0f, 1.0f, 1.0f};
  float _radius = 0.5f;
  float _height = 1.0f;
  float _tube = 0.15f;
  int _segments = 32;
  int _rows = 16;
  bool _closedLine = false;
};

// ── As a whole ───────────────────────────────────────────────────────────────

class PH_API PhGeometryTransformNode : public PhGeometryNode {
public:
  PhGeometryTransformNode();
  const PhVector3f &translation() const { return _translation; }
  void setTranslation(const PhVector3f &metres) {
    change(_translation, metres, "translation");
  }
  const PhVector3f &rotation() const { return _rotation; }
  void setRotation(const PhVector3f &degrees) {
    change(_rotation, degrees, "rotation");
  }
  const PhVector3f &scale() const { return _scale; }
  void setScale(const PhVector3f &scale) { change(_scale, scale, "scale"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhVector3f _translation{0.0f, 0.0f, 0.0f};
  PhVector3f _rotation{0.0f, 0.0f, 0.0f};
  PhVector3f _scale{1.0f, 1.0f, 1.0f};
};

// All that is wired into its one pin.
class PH_API PhGeometryMergeNode : public PhGeometryNode {
public:
  PhGeometryMergeNode();
  Geometry make(PhGeometryMaking &making) const override;
};

enum class PhGeometryCombine : uint8_t { Union, Subtract, Intersect };

// Both as the solids they are the surface of.
class PH_API PhGeometryBooleanNode : public PhGeometryNode {
public:
  PhGeometryBooleanNode();
  PhGeometryCombine operation() const { return _operation; }
  void setOperation(PhGeometryCombine operation) {
    change(_operation, operation, "operation");
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhGeometryCombine _operation = PhGeometryCombine::Subtract;
};

// ── A part of it ─────────────────────────────────────────────────────────────

// One that does something to those a formula says.
class PH_API PhGeometryWhereNode : public PhGeometryNode {
public:
  const std::string &where() const { return _where; }
  void setWhere(const std::string &formula) {
    change(_where, formula, "where");
  }
  std::vector<std::string> formulas() const override { return {_where}; }

protected:
  explicit PhGeometryWhereNode(const char *name);

private:
  std::string _where;
};

class PH_API PhGeometryExtrudeNode : public PhGeometryWhereNode {
public:
  PhGeometryExtrudeNode();
  float distance() const { return _distance; }
  void setDistance(float metres) { change(_distance, metres, "distance"); }
  float inset() const { return _inset; }
  void setInset(float share) {
    change(_inset, std::clamp(share, 0.0f, 1.0f), "inset");
  }
  bool isTogether() const { return _together; }
  void setTogether(bool together) { change(_together, together, "together"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  float _distance = 0.1f;
  float _inset = 0.0f;
  bool _together = false;
};

enum class PhGeometryNoiseWay : uint8_t { Normal, Any };

class PH_API PhGeometryNoiseNode : public PhGeometryWhereNode {
public:
  PhGeometryNoiseNode();
  PhGeometryNoiseWay way() const { return _way; }
  void setWay(PhGeometryNoiseWay way) { change(_way, way, "way"); }
  float amount() const { return _amount; }
  void setAmount(float metres) { change(_amount, metres, "amount"); }
  float size() const { return _size; }
  void setSize(float metres) {
    change(_size, std::max(metres, 0.0001f), "size");
  }
  int detail() const { return _detail; }
  void setDetail(int layers) {
    change(_detail, std::clamp(layers, 1, 8), "detail");
  }
  float flow() const { return _flow; }
  void setFlow(float flow) { change(_flow, flow, "flow"); }
  int seed() const { return _seed; }
  void setSeed(int seed) { change(_seed, seed, "seed"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhGeometryNoiseWay _way = PhGeometryNoiseWay::Normal;
  float _amount = 0.1f;
  float _size = 0.5f;
  int _detail = 3;
  float _flow = 0.0f;
  int _seed = 0;
};

class PH_API PhGeometrySetValueNode : public PhGeometryWhereNode {
public:
  PhGeometrySetValueNode();
  PhGeometryPart part() const { return _part; }
  void setPart(PhGeometryPart part) { change(_part, part, "part"); }
  const std::string &column() const { return _column; }
  void setColumn(const std::string &name) { change(_column, name, "column"); }
  const std::string &value() const { return _value; }
  void setValue(const std::string &formula) {
    change(_value, formula, "value");
  }
  std::vector<std::string> formulas() const override {
    return {where(), _value};
  }

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhGeometryPart _part = PhGeometryPart::Points;
  std::string _column = "color";
  std::string _value = "normal * 0.5 + 0.5";
};

class PH_API PhGeometryDeleteNode : public PhGeometryWhereNode {
public:
  PhGeometryDeleteNode();
  PhGeometryPart part() const { return _part; }
  void setPart(PhGeometryPart part) { change(_part, part, "part"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  PhGeometryPart _part = PhGeometryPart::Faces;
};

// ── More of it ───────────────────────────────────────────────────────────────

class PH_API PhGeometryScatterNode : public PhGeometryWhereNode {
public:
  PhGeometryScatterNode();
  float count() const { return _count; }
  void setCount(float count) { change(_count, std::max(count, 0.0f), "count"); }
  bool perSquareMetre() const { return _perSquareMetre; }
  void setPerSquareMetre(bool per) {
    change(_perSquareMetre, per, "perSquareMetre");
  }
  float spacing() const { return _spacing; }
  void setSpacing(float metres) {
    change(_spacing, std::max(metres, 0.0f), "spacing");
  }
  int seed() const { return _seed; }
  void setSeed(int seed) { change(_seed, seed, "seed"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  float _spacing = 0.0f;
  float _count = 100.0f;
  bool _perSquareMetre = false;
  int _seed = 0;
};

class PH_API PhGeometryCopyNode : public PhGeometryNode {
public:
  PhGeometryCopyNode();
  bool facesOut() const { return _facesOut; }
  void setFacesOut(bool out) { change(_facesOut, out, "facesOut"); }
  float size() const { return _size; }
  void setSize(float times) { change(_size, times, "size"); }
  float sizeSpread() const { return _sizeSpread; }
  void setSizeSpread(float share) {
    change(_sizeSpread, std::clamp(share, 0.0f, 1.0f), "sizeSpread");
  }
  float turnSpread() const { return _turnSpread; }
  void setTurnSpread(float degrees) {
    change(_turnSpread, std::clamp(degrees, 0.0f, 360.0f), "turnSpread");
  }
  int seed() const { return _seed; }
  void setSeed(int seed) { change(_seed, seed, "seed"); }

  Geometry make(PhGeometryMaking &making) const override;

private:
  bool _facesOut = true;
  float _size = 1.0f;
  float _sizeSpread = 0.0f;
  float _turnSpread = 0.0f;
  int _seed = 0;
};

// ── What it comes to ─────────────────────────────────────────────────────────

class PH_API PhGeometryOutputNode : public PhGeometryNode {
public:
  PhGeometryOutputNode();
  Geometry make(PhGeometryMaking &making) const override;
};
