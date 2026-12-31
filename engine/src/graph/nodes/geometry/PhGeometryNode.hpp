#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhGeometry.hpp"
#include "core/PhGeometryFormula.hpp"
#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class PhMesh3d;
class PhResource;
struct PhDistanceField;
struct PhSplineShape3d;

// What a node of a geometry graph is given to make something of, and where it
// says how that went (PhGeometryMaker).
class PH_API PhGeometryMaking {
public:
  using Geometry = PhGeometry::Ref;

  // What is wired into it, several as one; empty when nothing is. Never null.
  Geometry input(const std::string &name) const;
  // Those by themselves, in the order they were wired.
  const std::vector<Geometry> &inputs(const std::string &name) const;
  // The mesh the graph is used on; null where there is none.
  const std::shared_ptr<PhMesh3d> &mesh() const { return _mesh; }
  // The spline of that node, in its space; null as that is.
  const std::shared_ptr<const PhSplineShape3d> &spline() const {
    return _spline;
  }
  // How far places are from the solid of the graph, as last measured; null
  // until it was.
  const std::shared_ptr<const PhDistanceField> &solid() const { return _solid; }
  // What a formula can read by name, beside what the geometry has.
  const PhGeometryFormula::Given &given() const { return _given; }

  // How much of each of the part is meant, by a formula someone typed: all of
  // each when it is empty. Nothing, and an error reported, when it is wrong.
  std::optional<std::vector<float>> where(const PhGeometry &geometry,
                                          PhGeometryPart part,
                                          const std::string &formula);

  // What a formula someone typed comes to, of what is given alone. Nothing, and
  // an error reported, when that is no number.
  std::optional<double> number(const std::string &formula);

  // The last word is what the node says; without one it is what it made.
  void report(PhDiagnostic diagnostic) { _said = std::move(diagnostic); }
  bool hasFailed() const {
    return _said && _said->severity == PhSeverity::Error;
  }

private:
  friend class PhGeometryMaker;
  std::map<std::string, std::vector<Geometry>> _inputs;
  std::shared_ptr<PhMesh3d> _mesh;
  std::shared_ptr<const PhSplineShape3d> _spline;
  std::shared_ptr<const PhDistanceField> _solid;
  PhGeometryFormula::Given _given;
  std::optional<PhDiagnostic> _said;
};

// A box about the origin, and in how many cells along its longest side a solid
// is measured there.
struct PH_API PhGeometrySolidBox {
  PhVector3f size{2.0f, 2.0f, 2.0f};
  int cells = 64;
  bool operator==(const PhGeometrySolidBox &) const = default;
};

// A node that makes a geometry of the ones wired into it. It is never played:
// what a graph comes to is worked out from its end back (PhGeometryMaker), on
// any thread, on nodes made for that alone. The same of the same: what comes
// out depends on the node's properties, on what comes in, and on nothing else.
class PH_API PhGeometryNode : public PhGraphNode {
public:
  using Geometry = PhGeometry::Ref;

  // Null with an error reported when there is none to make.
  virtual Geometry make(PhGeometryMaking &making) const = 0;
  // Its properties that are formulas: what they read by name decides, too, what
  // comes out.
  virtual std::vector<std::string> formulas() const { return {}; }
  // Whether it starts from the mesh the graph is used on.
  virtual bool readsMesh() const { return false; }
  // Or from the spline of the node that is.
  virtual bool readsSpline() const { return false; }
  // Or from the graph's solid, and where that is to be measured.
  virtual std::optional<PhGeometrySolidBox> readsSolid() const { return {}; }
  // What it reads of the project: each is loaded before it makes anything, and
  // it does again when one of them is another.
  virtual std::vector<PhRef<PhResource>> resources() const { return {}; }
  // Whether it takes only one of what is wired into it, and which: the others
  // are never made. Nothing, with an error reported, when that cannot be said.
  virtual bool isChoosing() const { return false; }
  virtual std::optional<size_t> choose(PhGeometryMaking & /*making*/,
                                       size_t /*count*/) const {
    return 0;
  }
  bool readsPropertyPins() const override { return true; }

protected:
  // With that name, and a pin its geometry comes out of.
  explicit PhGeometryNode(const char *name, bool givesGeometry = true);

  // Whether a value can be called that, and be read in a formula.
  static bool isName(const std::string &text);

  template <typename T> void change(T &held, T value, const char *property) {
    if (held == value)
      return;
    held = std::move(value);
    notifyPropertyChanged(property);
  }
};

// A number, or several, worked out of what the graph is given: into the pin of
// a property (PhGraphNode::exposeProperty).
class PH_API PhGeometryNumberNode : public PhGraphNode {
public:
  PhGeometryNumberNode();
  const std::string &formula() const { return _formula; }
  void setFormula(const std::string &formula);

private:
  std::string _formula = "1";
};
