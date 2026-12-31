#include "graph/nodes/geometry/PhGeometryFlowNodes.hpp"

#include "core/PhGeometryModify.hpp"
#include "core/PhGeometryRebuild.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhMeshRebuild.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhDistanceField.hpp"

#include <array>
#include <cmath>

// ── Repeat ───────────────────────────────────────────────────────────────────

PhGeometryRepeatNode::PhGeometryRepeatNode() : PhGeometryNode("Repeat Begin") {
  addInput("geometry", "geometry");
}

std::vector<PhGeometryNode::Geometry>
PhGeometryRepeatNode::parts(const Geometry &geometry) const {
  switch (_each) {
  case PhGeometryEach::Pieces:
    return PhGeometryRebuild::split(geometry, _column);
  case PhGeometryEach::Faces:
    return PhGeometryRebuild::each(geometry, PhGeometryPart::Faces);
  case PhGeometryEach::Points:
    return PhGeometryRebuild::each(geometry, PhGeometryPart::Points);
  case PhGeometryEach::Times:
    break;
  }
  return {geometry};
}

PhGeometryNode::Geometry
PhGeometryRepeatNode::make(PhGeometryMaking &making) const {
  return making.input("geometry");
}

PhGeometryRepeatEndNode::PhGeometryRepeatEndNode()
    : PhGeometryNode("Repeat End") {
  addInput("geometry", "geometry");
}

PhGeometryNode::Geometry
PhGeometryRepeatEndNode::make(PhGeometryMaking &making) const {
  return making.input("geometry");
}

// ── Switch ───────────────────────────────────────────────────────────────────

PhGeometrySwitchNode::PhGeometrySwitchNode() : PhGeometryNode("Switch") {
  addInput("geometry", "geometry")->setAllowsMultipleConnections(true);
}

std::optional<size_t> PhGeometrySwitchNode::choose(PhGeometryMaking &making,
                                                   size_t count) const {
  const auto which = making.number(_which);
  if (!which)
    return std::nullopt;
  return static_cast<size_t>(std::clamp(
      std::floor(*which), 0.0, static_cast<double>(count > 0 ? count - 1 : 0)));
}

PhGeometryNode::Geometry
PhGeometrySwitchNode::make(PhGeometryMaking &making) const {
  return making.input("geometry");
}

// ── Solid to Mesh ────────────────────────────────────────────────────────────

PhGeometrySolidNode::PhGeometrySolidNode() : PhGeometryNode("Solid to Mesh") {
  addInput("distance", "float");
}

void PhGeometrySolidNode::setSize(const PhVector3f &size) {
  change(_box.size,
         PhVector3f(Eigen::Vector3f(size.toEigen().cwiseMax(0.001f))), "size");
}

PhGeometryNode::Geometry
PhGeometrySolidNode::make(PhGeometryMaking &making) const {
  const auto &field = making.solid();
  if (!field) {
    making.report(PhDiagnostic::info("The solid is not measured yet."));
    return std::make_shared<PhGeometry>();
  }
  const auto at = [&](const PhVector3f &place) {
    std::array<uint32_t, 3> corner;
    std::array<float, 3> share;
    for (int axis = 0; axis < 3; ++axis) {
      const float along =
          std::clamp((place[axis] - field->origin[axis]) / field->cell, 0.0f,
                     static_cast<float>(field->corners[axis] - 1));
      corner[axis] =
          std::min(static_cast<uint32_t>(along), field->corners[axis] - 2);
      share[axis] = along - static_cast<float>(corner[axis]);
    }
    double sum = 0.0;
    for (uint32_t i = 0; i < 8; ++i) {
      double much = 1.0;
      size_t index = 0, step = 1;
      for (int axis = 0; axis < 3; ++axis) {
        const uint32_t side = (i >> axis) & 1u;
        much *= side ? share[axis] : 1.0f - share[axis];
        index += (corner[axis] + side) * step;
        step *= field->corners[axis];
      }
      if (much > 0.0)
        sum += much * double(field->values[index]);
    }
    return -sum;
  };
  const auto mesh = PhMeshRebuild::surfaceOf(
      at, _box.size, _box.size.toEigen().maxCoeff() / float(_box.cells),
      _box.cells);
  if (!mesh || mesh->indexCount() == 0) {
    making.report(PhDiagnostic::info(
        "Nothing of the solid is in the box: make its size larger."));
    return std::make_shared<PhGeometry>();
  }
  return PhGeometryModify::fromMesh(*mesh);
}

// ── Registration ─────────────────────────────────────────────────────────────

PH_REGISTRATION {
  PhEnum<PhGeometryEach>("GeometryEach")
      .module("Geometry")
      .value("Pieces", PhGeometryEach::Pieces)
      .value("Faces", PhGeometryEach::Faces)
      .value("Points", PhGeometryEach::Points)
      .value("Times", PhGeometryEach::Times);

  using Repeat = PhGeometryRepeatNode;
  PhType<Repeat>("GeometryRepeatNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Repeat Begin")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "What is wired between this and a Repeat End is done once for "
                "each piece, face or point, or a number of times, each time to "
                "what the last one made. Formulas there have \"turn\", from "
                "0, and \"turns\".")
      .property("each", &Repeat::each, &Repeat::setEach)
      .meta(PhMeta::Description,
            "What comes out for each turn: one of these, or, for Times, what "
            "the turn before made.")
      .property("column", &Repeat::column, &Repeat::setColumn)
      .meta(PhMeta::EditorVisibleWhen, "each")
      .meta(PhMeta::EditorVisibleEquals, "Pieces")
      .meta(PhMeta::Description,
            "The value the faces of one piece share. Without such a value it "
            "is taken apart where it does not hang together.")
      .property("times", &Repeat::times, &Repeat::setTimes)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, Repeat::kMostTurns)
      .meta(PhMeta::EditorVisibleWhen, "each")
      .meta(PhMeta::EditorVisibleEquals, "Times");

  PhType<PhGeometryRepeatEndNode>("GeometryRepeatEndNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Repeat End")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "Where the turns of the Repeat Begin before it end. What each "
                "made is one here, or, for Times, it is what the last made.");

  using Switch = PhGeometrySwitchNode;
  PhType<Switch>("GeometrySwitchNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Switch")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "One of the geometries wired into it. The others are not even "
                "made.")
      .property("which", &Switch::which, &Switch::setWhich)
      .meta(PhMeta::Description,
            "The first is 0, in the order they were wired; past the last is "
            "the last. A formula: \"kind\", with what the Graph Input "
            "declares by name, or in a repeat \"turn % 3\".");

  using Solid = PhGeometrySolidNode;
  PhType<Solid>("GeometrySolidNode")
      .module("Geometry")
      .constructor<>()
      .base<PhGeometryNode>()
      .typeMeta(PhMeta::Label, "Solid to Mesh")
      .typeMeta(PhMeta::Category, "Geometry")
      .typeMeta(PhMeta::Description,
                "The surface of a solid as faces, for the nodes that change "
                "those: wire into it what a Solid Output takes as its "
                "distance. A graph has one solid.")
      .property("size", &Solid::size, &Solid::setSize)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "The box about the origin it is looked for in; what is beyond is "
            "cut off.")
      .property("cells", &Solid::cells, &Solid::setCells)
      .meta(PhMeta::Min, 4)
      .meta(PhMeta::Max, 200)
      .meta(PhMeta::Description,
            "How fine it is: into how many the longest side is parted. What "
            "is thinner than one is lost.");
}
