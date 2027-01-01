#include <PhEngine.hpp>
#include <core/PhGeometryModify.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhShowClock.hpp>
#include <graph/PhGeometryMaker.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGroupNode.hpp>
#include <graph/nodes/geometry/PhGeometryAssetNodes.hpp>
#include <graph/nodes/geometry/PhGeometryFlowNodes.hpp>
#include <graph/nodes/geometry/PhGeometryLineNodes.hpp>
#include <graph/nodes/geometry/PhGeometryMeshNodes.hpp>
#include <graph/nodes/geometry/PhGeometryNodes.hpp>
#include <graph/nodes/geometry/PhGeometryTerrainNodes.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <graph/nodes/graph/PhGraphOutputNode.hpp>
#include <graph/run/PhGraphParts.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <resource/graph/PhShaderFunctionResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhGeometryGraphComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhSplineComponent3d.hpp>
#include "PhGraphAssetsTest.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// A shape made of nodes: what the nodes make, that only what changed is made
// again, and where what is wrong is said.
namespace {

using Values = std::map<std::string, PhVariant>;

struct Shape {
  PhGraph graph;
  PhGeometryMaker maker;
  PhGeometryMaker::Request request;

  Shape() { graph.setFamily(PhGeometryGraphResource::kFamily); }

  template <typename T> T &add() {
    auto made = std::make_shared<T>();
    T &node = *made;
    graph.addNode(std::move(made));
    return node;
  }
  void wire(PhGraphNode &from, PhGraphNode &to,
            const std::string &input = "geometry",
            const std::string &output = "geometry") {
    ASSERT_TRUE(graph.connect(from.findOutput(output), to.findInput(input)))
        << from.name() << " to " << to.name() << "." << input;
  }
  void declare(const std::vector<std::string> &lines) {
    add<PhGraphInputNode>().setParameters(lines);
  }
  // The graph as it is now, worked out.
  PhGeometryMaker::Result make() {
    auto model = std::make_shared<PhInlinedGraph>();
    model->model = PhGraphArchive::saveGraph(graph);
    request.model = std::move(model);
    return maker.make(request);
  }
  // Those made anew by the last call.
  static size_t madeIn(const PhGeometryMaker::Result &result) {
    size_t count = 0;
    for (const auto &[id, report] : result.nodes)
      count += report.isKept ? 0 : 1;
    return count;
  }
};

PhGeometryMaker::Report reportOf(const PhGeometryMaker::Result &result,
                                 const PhGraphNode &node) {
  const auto found = result.nodes.find(node.id());
  return found == result.nodes.end() ? PhGeometryMaker::Report{}
                                     : found->second;
}

} // namespace

TEST(PhGeometryGraph, MakesAShapeOfItsNodes) {
  Shape shape;
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &extrude = shape.add<PhGeometryExtrudeNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  extrude.setWhere("normal.y > 0.5");
  extrude.setDistance(1.0f);
  shape.wire(box, extrude);
  shape.wire(extrude, output);

  const auto result = shape.make();
  ASSERT_TRUE(result.geometry) << result.status.message;
  EXPECT_EQ(result.status.severity, PhSeverity::Ok) << result.status.message;
  EXPECT_EQ(result.geometry->faceCount(), 10u);
  ASSERT_TRUE(result.mesh);
  EXPECT_NEAR(result.mesh->localBounds().max.y(), 1.5f, 1e-5f);
  EXPECT_NEAR(result.mesh->localBounds().min.y(), -0.5f, 1e-5f);
  EXPECT_EQ(reportOf(result, box).faces, 6u);
  EXPECT_EQ(reportOf(result, extrude).faces, 10u);
  EXPECT_FALSE(result.usesTime);
  EXPECT_FALSE(result.readsMesh);
}

TEST(PhGeometryGraph, MakesAgainOnlyWhatIsAfterAChange) {
  Shape shape;
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &noise = shape.add<PhGeometryNoiseNode>();
  auto &transform = shape.add<PhGeometryTransformNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(box, noise);
  shape.wire(noise, transform);
  shape.wire(transform, output);

  const auto first = shape.make();
  ASSERT_TRUE(first.geometry);
  EXPECT_EQ(Shape::madeIn(first), 4u);

  const auto same = shape.make();
  EXPECT_EQ(Shape::madeIn(same), 0u);
  EXPECT_EQ(same.geometry, first.geometry);
  EXPECT_EQ(same.mesh, first.mesh) << "nothing to upload again";

  // Moved about in the editor, it is the same graph.
  noise.setPosition({500.0f, 20.0f});
  EXPECT_EQ(Shape::madeIn(shape.make()), 0u);

  transform.setTranslation({1.0f, 0.0f, 0.0f});
  const auto moved = shape.make();
  EXPECT_EQ(Shape::madeIn(moved), 2u) << "the Transform and the Output";
  EXPECT_TRUE(reportOf(moved, noise).isKept);

  // Back again: it is still there.
  transform.setTranslation({0.0f, 0.0f, 0.0f});
  EXPECT_EQ(Shape::madeIn(shape.make()), 0u);

  // The same of the same, by another.
  PhGeometryMaker other;
  const auto again = other.make(shape.request);
  ASSERT_TRUE(again.geometry);
  EXPECT_TRUE(again.geometry->isSameAs(*first.geometry));
}

TEST(PhGeometryGraph, WhatLeadsNowhereCostsNothing) {
  Shape shape;
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &aside = shape.add<PhGeometryNoiseNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(box, aside);
  shape.wire(box, output);
  EXPECT_EQ(Shape::madeIn(shape.make()), 2u);

  // Looked at by itself it is.
  shape.request.show = aside.id();
  const auto shown = shape.make();
  EXPECT_EQ(Shape::madeIn(shown), 1u);
  EXPECT_FALSE(shown.nodes.contains(output.id()));
}

TEST(PhGeometryGraph, ValuesReachFormulasAndPins) {
  Shape shape;
  shape.declare({"height (number 0..5) = 2", "tall (number) = 0.5"});
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &extrude = shape.add<PhGeometryExtrudeNode>();
  auto &number = shape.add<PhGeometryNumberNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  extrude.setWhere("normal.y > tall");
  number.setFormula("height * 2");
  ASSERT_TRUE(extrude.exposeProperty("distance"));
  EXPECT_FALSE(extrude.exposeProperty("where")) << "a wire has numbers";
  shape.wire(box, extrude);
  shape.wire(number, extrude, "distance", "value");
  shape.wire(extrude, output);

  EXPECT_NEAR(shape.make().mesh->localBounds().max.y(), 4.5f, 1e-5f);
  shape.request.values = {{"height", PhVariant(1.0)}};
  const auto lower = shape.make();
  EXPECT_NEAR(lower.mesh->localBounds().max.y(), 2.5f, 1e-5f);
  EXPECT_TRUE(reportOf(lower, box).isKept);
  shape.request.values = {{"tall", PhVariant(2.0)}};
  EXPECT_NEAR(shape.make().mesh->localBounds().max.y(), 0.5f, 1e-5f)
      << "no face is that far up";

  // One that nothing reads changes nothing.
  shape.request.values["other"] = PhVariant(3.0);
  EXPECT_EQ(Shape::madeIn(shape.make()), 0u);
}

TEST(PhGeometryGraph, AWireOfTheGraphInputSetsAProperty) {
  Shape shape;
  auto &input = shape.add<PhGraphInputNode>();
  input.setParameters({"wide (vec3) = [2, 1, 1]", "even (number) = 3"});
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  ASSERT_TRUE(box.exposeProperty("size"));
  shape.wire(input, box, "size", "wide");
  shape.wire(box, output);
  EXPECT_NEAR(shape.make().mesh->localBounds().max.x(), 1.0f, 1e-5f);

  // One number is all three.
  for (auto *wire : shape.graph.connections())
    if (wire->toPort() == box.propertyPin("size"))
      shape.graph.removeConnection(wire);
  shape.wire(input, box, "size", "even");
  const auto result = shape.make();
  EXPECT_NEAR(result.mesh->localBounds().max.x(), 1.5f, 1e-5f);
  EXPECT_NEAR(result.mesh->localBounds().max.y(), 1.5f, 1e-5f);
}

TEST(PhGeometryGraph, WhatReadsTheTimeGoesOn) {
  Shape shape;
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &set = shape.add<PhGeometrySetValueNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  set.setColumn("position");
  set.setValue("position + vec3(0, time, 0)");
  shape.wire(box, set);
  shape.wire(set, output);
  shape.request.time = 1.0;
  const auto one = shape.make();
  EXPECT_TRUE(one.usesTime);
  EXPECT_NEAR(one.mesh->localBounds().max.y(), 1.5f, 1e-5f);
  const size_t kept = shape.maker.keptBytes();
  for (int i = 0; i < 20; ++i) {
    shape.request.time += 0.1;
    const auto result = shape.make();
    EXPECT_EQ(Shape::madeIn(result), 2u) << "not the box";
  }
  EXPECT_EQ(shape.maker.keptBytes(), kept) << "moments that are over go";

  // Declared, it is a value like any other.
  shape.declare({"time (number) = 0"});
  EXPECT_FALSE(shape.make().usesTime);
}

TEST(PhGeometryGraph, SaysWhatIsWrongWhereItIs) {
  Shape shape;
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &remove = shape.add<PhGeometryDeleteNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(box, remove);
  shape.wire(remove, output);

  const auto untold = shape.make();
  EXPECT_EQ(untold.geometry->faceCount(), 6u) << "nothing until it is told";
  EXPECT_EQ(reportOf(untold, remove).said.severity, PhSeverity::Info);

  remove.setWhere("nomal.y > 0");
  const auto wrong = shape.make();
  EXPECT_FALSE(wrong.geometry);
  EXPECT_FALSE(wrong.mesh);
  EXPECT_EQ(wrong.status.severity, PhSeverity::Error);
  EXPECT_NE(wrong.status.message.find("Delete"), std::string::npos)
      << wrong.status.message;
  const auto said = reportOf(wrong, remove).said;
  EXPECT_EQ(said.severity, PhSeverity::Error);
  EXPECT_NE(said.message.find("nomal"), std::string::npos) << said.message;
  EXPECT_FALSE(wrong.nodes.contains(output.id()))
      << "what comes after it has nothing wrong";

  remove.setWhere("normal.y > 0.5");
  EXPECT_EQ(shape.make().geometry->faceCount(), 5u);
}

TEST(PhGeometryGraph, AGraphWithoutAnEndSaysSo) {
  Shape shape;
  shape.add<PhGeometryShapeNode>();
  const auto result = shape.make();
  EXPECT_FALSE(result.geometry);
  EXPECT_EQ(result.status.severity, PhSeverity::Info);

  auto &output = shape.add<PhGeometryOutputNode>();
  EXPECT_TRUE(shape.make().geometry->isEmpty()) << "nothing wired in";
  auto &merge = shape.add<PhGeometryMergeNode>();
  auto &noise = shape.add<PhGeometryNoiseNode>();
  shape.wire(merge, noise);
  shape.wire(noise, merge);
  shape.wire(merge, output);
  const auto circle = shape.make();
  EXPECT_FALSE(circle.geometry);
  EXPECT_NE(circle.status.message.find("circle"), std::string::npos)
      << circle.status.message;
}

TEST(PhGeometryGraph, PutsAShapeAllOverAnother) {
  Shape shape;
  auto &ground = shape.add<PhGeometryShapeNode>();
  ground.setShape(PhGeometryShape::Grid);
  ground.setSize({10.0f, 1.0f, 10.0f});
  auto &scatter = shape.add<PhGeometryScatterNode>();
  scatter.setCount(500.0f);
  scatter.setWhere("position.x > 0");
  auto &cone = shape.add<PhGeometryShapeNode>();
  cone.setShape(PhGeometryShape::Cone);
  cone.setSegments(8);
  auto &copy = shape.add<PhGeometryCopyNode>();
  auto &merge = shape.add<PhGeometryMergeNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(ground, scatter);
  shape.wire(scatter, copy, "points");
  shape.wire(cone, copy, "shape");
  shape.wire(ground, merge);
  shape.wire(copy, merge);
  shape.wire(merge, output);
  const auto result = shape.make();
  ASSERT_TRUE(result.geometry) << result.status.message;
  EXPECT_EQ(result.geometry->copyCount(), 500u);
  EXPECT_EQ(result.geometry->faceCount(), 32u * 16u) << "the ground";
  for (const PhGeometry::Copy &one : result.geometry->copies())
    EXPECT_GT(one.place(0, 3), -0.01f);
}

TEST(PhGeometryGraph, CutsHolesWithCopies) {
  Shape shape;
  auto &plate = shape.add<PhGeometryShapeNode>();
  plate.setSize({4.0f, 0.2f, 4.0f});
  auto &points = shape.add<PhGeometryShapeNode>();
  points.setShape(PhGeometryShape::Grid);
  points.setSize({2.0f, 1.0f, 2.0f});
  points.setSegments(1);
  points.setRows(1);
  auto &drill = shape.add<PhGeometryShapeNode>();
  drill.setSize({0.5f, 1.0f, 0.5f});
  auto &copy = shape.add<PhGeometryCopyNode>();
  auto &cut = shape.add<PhGeometryBooleanNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(points, copy, "points");
  shape.wire(drill, copy, "shape");
  shape.wire(plate, cut);
  shape.wire(copy, cut, "other");
  shape.wire(cut, output);
  const auto result = shape.make();
  ASSERT_TRUE(result.geometry) << result.status.message;
  // The volume of what is left, of its triangles.
  double volume = 0.0;
  const PhMesh3d &mesh = *result.mesh;
  const auto vertices = mesh.vertices();
  const std::span corners(
      reinterpret_cast<const uint32_t *>(mesh.indexData().data()),
      mesh.indexCount());
  for (size_t i = 0; i + 2 < corners.size(); i += 3)
    volume += vertices[corners[i]].position.toEigen().dot(
                  vertices[corners[i + 1]].position.toEigen().cross(
                      vertices[corners[i + 2]].position.toEigen())) /
              6.0;
  EXPECT_NEAR(std::abs(volume), (16.0 - 4 * 0.25) * 0.2, 1e-3);

  // A sheet has no inside to cut out of.
  plate.setShape(PhGeometryShape::Grid);
  const auto open = shape.make();
  EXPECT_FALSE(open.geometry);
  EXPECT_EQ(reportOf(open, cut).said.severity, PhSeverity::Error);
}

TEST(PhGeometryGraph, SetsValuesByName) {
  Shape shape;
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &color = shape.add<PhGeometrySetValueNode>();
  color.setPart(PhGeometryPart::Faces);
  color.setValue("vec3(1, 0, 0)");
  color.setWhere("normal.y > 0.5");
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(box, color);
  shape.wire(color, output);
  const auto result = shape.make();
  ASSERT_TRUE(result.geometry) << result.status.message;
  const auto *colors =
      result.geometry->find<PhVector4f>(PhGeometryPart::Faces, "color");
  ASSERT_TRUE(colors);
  int red = 0;
  for (const PhVector4f &one : *colors) {
    EXPECT_EQ(one.w(), 1.0f);
    red += one.y() == 0.0f ? 1 : 0;
  }
  EXPECT_EQ(red, 1) << "the others are white";

  color.setColumn("index");
  EXPECT_FALSE(shape.make().geometry) << "that is what a formula reads";
  color.setColumn("uv");
  EXPECT_FALSE(shape.make().geometry) << "three numbers for two";
  color.setColumn("my value");
  EXPECT_FALSE(shape.make().geometry);
  color.setColumn("mine");
  EXPECT_TRUE(shape.make().geometry);
}

TEST(PhGeometryGraph, GoesThroughGroups) {
  Shape shape;
  auto &group = shape.add<PhGroupNode>();
  const auto inside = [&]<typename T>() {
    return static_cast<T *>(group.addNode(std::make_shared<T>()));
  };
  // It comes with the nodes that declare its pins.
  PhGraphInputNode *in = nullptr;
  PhGraphOutputNode *out = nullptr;
  for (auto *node : group.container().nodes()) {
    if (auto *input = dynamic_cast<PhGraphInputNode *>(node))
      in = input;
    if (auto *output = dynamic_cast<PhGraphOutputNode *>(node))
      out = output;
  }
  ASSERT_TRUE(in && out);
  in->setParameters({"from (geometry)", "up (number) = 3"});
  out->setResults({"to (geometry)"});
  auto *number = inside.operator()<PhGeometryNumberNode>();
  number->setFormula("vec3(0, up, 0)");
  auto *move = inside.operator()<PhGeometryTransformNode>();
  ASSERT_TRUE(move->exposeProperty("translation"));
  const auto join = [&](PhGraphNode *from, const char *output, PhGraphNode *to,
                        const char *input) {
    EXPECT_TRUE(group.container().connect(from->findOutput(output),
                                          to->findInput(input)))
        << output << " to " << input;
  };
  join(in, "from", move, "geometry");
  join(number, "value", move, "translation");
  join(move, "geometry", out, "to");
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(box, group, "from");
  shape.wire(group, output, "geometry", "to");
  const auto result = shape.make();
  ASSERT_TRUE(result.geometry) << result.status.message;
  EXPECT_NEAR(result.mesh->localBounds().max.y(), 3.5f, 1e-5f);

  // What is wired into the group is what is read by that name in it.
  auto &other = shape.add<PhGeometryNumberNode>();
  other.setFormula("time + 1");
  shape.wire(other, group, "up", "value");
  shape.request.time = 4.0;
  const auto higher = shape.make();
  ASSERT_TRUE(higher.geometry) << higher.status.message;
  EXPECT_NEAR(higher.mesh->localBounds().max.y(), 5.5f, 1e-5f);
  EXPECT_TRUE(higher.usesTime);
}

TEST(PhGeometryGraph, EachNodeWorksAsItComes) {
  size_t count = 0;
  for (PhTypeInfo *type : PhTypeRegistry::allTypes()) {
    if (!type || type->isAbstract() || type->constructors().empty() ||
        !PhTypeRegistry::isDerivedFrom(type->name(), "GeometryNode"))
      continue;
    Shape shape;
    const auto node =
        std::static_pointer_cast<PhGeometryNode>(type->create().objectRef());
    ASSERT_TRUE(node) << type->name();
    if (std::dynamic_pointer_cast<PhGeometryOutputNode>(node) ||
        std::dynamic_pointer_cast<PhGeometryRepeatEndNode>(node) ||
        std::dynamic_pointer_cast<PhGeometrySolidNode>(node))
      continue; // no good by themselves
    const PhGraphPort *made = node->findOutput("geometry");
    if (!made)
      continue;
    ++count;
    SCOPED_TRACE(type->name());
    shape.graph.addNode(node);
    auto &box = shape.add<PhGeometryShapeNode>();
    auto &ground = shape.add<PhGeometryTerrainNode>();
    ground.setCells(32);
    auto &output = shape.add<PhGeometryOutputNode>();
    // What works on ground does so on nothing else.
    const bool onGround =
        std::dynamic_pointer_cast<PhGeometryGroundNode>(node) ||
        std::dynamic_pointer_cast<PhGeometryTerrainValuesNode>(node);
    for (const PhGraphPort *input : node->inputs())
      if (input->dataType() == "geometry") {
        if (onGround && input->name() == "geometry")
          shape.wire(ground, *node, input->name());
        else
          shape.wire(box, *node, input->name());
      }
    shape.wire(*node, output);
    const auto result = shape.make();
    EXPECT_TRUE(result.geometry) << result.status.message;
    EXPECT_NE(result.status.severity, PhSeverity::Error)
        << result.status.message;
    if (result.geometry)
      for (const PhVector3f &at : result.geometry->positions())
        ASSERT_TRUE(at.toEigen().allFinite());
    // As it was saved, it is the same.
    const auto again = shape.make();
    EXPECT_EQ(Shape::madeIn(again), 0u);
  }
  EXPECT_GT(count, 25u);
}

TEST(PhGeometryGraph, WhatANodeIsSetToIsWhatItMakes) {
  // A size that was lost on the way to the maker made these do nothing.
  Shape shape;
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &bevel = shape.add<PhGeometryBevelNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(box, bevel);
  shape.wire(bevel, output);
  auto result = shape.make();
  ASSERT_TRUE(result.geometry);
  EXPECT_EQ(result.geometry->faceCount(), 26u); // 6, 12 edges and 8 corners
  bevel.setSize(0.2f);
  result = shape.make();
  float least = 1.0f;
  for (const PhVector3f &at : result.geometry->positions())
    least = std::min(least, std::abs(at.x()));
  EXPECT_NEAR(least, 0.3f, 1e-4f);

  Shape other;
  auto &rod = other.add<PhGeometryShapeNode>();
  auto &taper = other.add<PhGeometryDeformNode>();
  auto &end = other.add<PhGeometryOutputNode>();
  taper.setKind(PhGeometryDeform::Taper);
  taper.setEndWidth(0.25f);
  other.wire(rod, taper);
  other.wire(taper, end);
  result = other.make();
  ASSERT_TRUE(result.geometry);
  for (const PhVector3f &at : result.geometry->positions())
    EXPECT_NEAR(std::abs(at.x()), at.y() > 0.0f ? 0.125f : 0.5f, 1e-4f);
}

TEST(PhGeometryGraph, TheSidesOfLettersAreDrawnWithTheOneMaterial) {
  Shape shape;
  auto &text = shape.add<PhGeometryTextNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(text, output);
  const auto slots = [&] {
    std::set<uint32_t> found;
    const auto result = shape.make();
    if (result.mesh)
      for (const auto &range : result.mesh->subMeshes())
        found.insert(range.materialSlotIndex);
    return found;
  };
  EXPECT_EQ(slots(), std::set<uint32_t>{0});
  text.setSideMaterial(1);
  EXPECT_EQ(slots(), (std::set<uint32_t>{0, 1}));
}

TEST(PhGeometryGraph, ALineBecomesATube) {
  Shape shape;
  auto &curve = shape.add<PhGeometryCurveNode>();
  auto &sweep = shape.add<PhGeometrySweepNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  curve.setPoints("0 0 0\n\n0, 2, 0, 3\n");
  curve.setRound(false);
  sweep.setRadius(0.5f);
  sweep.setSides(16);
  shape.wire(curve, sweep);
  shape.wire(sweep, output);
  const auto result = shape.make();
  ASSERT_TRUE(result.mesh) << result.status.message;
  EXPECT_NEAR(result.mesh->localBounds().max.y(), 2.0f, 1e-5f);
  EXPECT_NEAR(result.mesh->localBounds().max.x(), 1.5f, 1e-4f);
  EXPECT_EQ(result.geometry->faceCount(), 18u);

  curve.setPoints("0 0 0\n1 2\n");
  const auto wrong = shape.make();
  EXPECT_EQ(reportOf(wrong, curve).said.severity, PhSeverity::Error);
  EXPECT_NE(reportOf(wrong, curve).said.message.find("Line 2"),
            std::string::npos)
      << reportOf(wrong, curve).said.message;
}

// ── Again and again ──────────────────────────────────────────────────────────

TEST(PhGeometryGraph, RepeatsForEachPoint) {
  Shape shape;
  auto &points = shape.add<PhGeometryShapeNode>();
  points.setShape(PhGeometryShape::Line);
  auto &begin = shape.add<PhGeometryRepeatNode>();
  begin.setEach(PhGeometryEach::Points);
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &copy = shape.add<PhGeometryCopyNode>();
  auto &extrude = shape.add<PhGeometryExtrudeNode>();
  auto &distance = shape.add<PhGeometryNumberNode>();
  auto &end = shape.add<PhGeometryRepeatEndNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  // The first is as high as a box, and each after it one more.
  distance.setFormula("turn + 1");
  extrude.setWhere("normal.y > 0.5");
  ASSERT_TRUE(extrude.exposeProperty("distance"));
  shape.wire(distance, extrude, "distance", "value");
  shape.wire(points, begin);
  shape.wire(begin, copy, "points");
  shape.wire(box, extrude);
  shape.wire(extrude, copy, "shape");
  shape.wire(copy, end);
  shape.wire(end, output);

  const auto result = shape.make();
  ASSERT_TRUE(result.geometry) << result.status.message;
  EXPECT_EQ(result.status.severity, PhSeverity::Ok) << result.status.message;
  const size_t count = reportOf(result, points).points;
  ASSERT_GT(count, 1u);
  EXPECT_EQ(result.geometry->copyCount(), count);
  EXPECT_NEAR(result.mesh->localBounds().max.y(), 1.5f + float(count), 1e-4f)
      << "the last is a metre up";

  // None of it is made again when nothing changed.
  EXPECT_EQ(Shape::madeIn(shape.make()), 0u);
}

TEST(PhGeometryGraph, RepeatsWhatTheLastTurnMade) {
  Shape shape;
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &begin = shape.add<PhGeometryRepeatNode>();
  begin.setEach(PhGeometryEach::Times);
  begin.setTimes(5);
  auto &transform = shape.add<PhGeometryTransformNode>();
  transform.setTranslation({0.0f, 1.0f, 0.0f});
  auto &end = shape.add<PhGeometryRepeatEndNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(box, begin);
  shape.wire(begin, transform);
  shape.wire(transform, end);
  shape.wire(end, output);
  auto result = shape.make();
  ASSERT_TRUE(result.mesh) << result.status.message;
  EXPECT_NEAR(result.mesh->localBounds().max.y(), 5.5f, 1e-4f);
  EXPECT_EQ(result.geometry->faceCount(), 6u);

  // Within it, as after the first.
  shape.request.show = transform.id();
  EXPECT_NEAR(shape.make().mesh->localBounds().max.y(), 1.5f, 1e-4f);
  shape.request.show.clear();

  // None at all is what comes in.
  begin.setTimes(0);
  EXPECT_NEAR(shape.make().mesh->localBounds().max.y(), 0.5f, 1e-4f);
}

TEST(PhGeometryGraph, ARepeatMayBeInAnother) {
  Shape shape;
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &outer = shape.add<PhGeometryRepeatNode>();
  auto &inner = shape.add<PhGeometryRepeatNode>();
  outer.setEach(PhGeometryEach::Times);
  outer.setTimes(3);
  inner.setEach(PhGeometryEach::Times);
  inner.setTimes(2);
  auto &up = shape.add<PhGeometryTransformNode>();
  up.setTranslation({0.0f, 1.0f, 0.0f});
  auto &aside = shape.add<PhGeometryTransformNode>();
  aside.setTranslation({1.0f, 0.0f, 0.0f});
  auto &innerEnd = shape.add<PhGeometryRepeatEndNode>();
  auto &outerEnd = shape.add<PhGeometryRepeatEndNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(box, outer);
  shape.wire(outer, aside);
  shape.wire(aside, inner);
  shape.wire(inner, up);
  shape.wire(up, innerEnd);
  shape.wire(innerEnd, outerEnd);
  shape.wire(outerEnd, output);
  const auto result = shape.make();
  ASSERT_TRUE(result.mesh) << result.status.message;
  EXPECT_NEAR(result.mesh->localBounds().max.y(), 6.5f, 1e-4f);
  EXPECT_NEAR(result.mesh->localBounds().max.x(), 3.5f, 1e-4f);
}

TEST(PhGeometryGraph, ARepeatSaysWhatItLacks) {
  Shape shape;
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &begin = shape.add<PhGeometryRepeatNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(box, begin);
  shape.wire(begin, output);
  auto result = shape.make();
  EXPECT_TRUE(result.geometry);
  EXPECT_EQ(result.status.severity, PhSeverity::Warning)
      << result.status.message;

  Shape other;
  auto &alone = other.add<PhGeometryShapeNode>();
  auto &end = other.add<PhGeometryRepeatEndNode>();
  auto &out = other.add<PhGeometryOutputNode>();
  other.wire(alone, end);
  other.wire(end, out);
  result = other.make();
  EXPECT_EQ(reportOf(result, end).said.severity, PhSeverity::Error);
}

TEST(PhGeometryGraph, ASwitchMakesOnlyWhatItTakes) {
  Shape shape;
  shape.declare({"kind (number) = 1"});
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &ball = shape.add<PhGeometryShapeNode>();
  ball.setShape(PhGeometryShape::Sphere);
  auto &which = shape.add<PhGeometrySwitchNode>();
  which.setWhich("kind");
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(box, which);
  shape.wire(ball, which);
  shape.wire(which, output);
  auto result = shape.make();
  ASSERT_TRUE(result.geometry) << result.status.message;
  EXPECT_GT(result.geometry->faceCount(), 6u);
  EXPECT_FALSE(result.nodes.contains(box.id()));
  shape.request.values["kind"] = PhVariant(0.0);
  result = shape.make();
  EXPECT_EQ(result.geometry->faceCount(), 6u);
  EXPECT_FALSE(result.nodes.contains(ball.id()));
  which.setWhich("nothing");
  EXPECT_EQ(shape.make().status.severity, PhSeverity::Error);
}

// ── What it reads ────────────────────────────────────────────────────────────

TEST(PhGeometryGraph, LettersArePieces) {
  Shape shape;
  auto &text = shape.add<PhGeometryTextNode>();
  text.setText("HO H");
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(text, output);
  const auto result = shape.make();
  if (!result.geometry)
    GTEST_SKIP() << result.status.message; // a machine without a font
  const auto *pieces =
      result.geometry->find<int32_t>(PhGeometryPart::Faces, "piece");
  ASSERT_TRUE(pieces);
  EXPECT_EQ(*std::ranges::max_element(*pieces), 2);
  const PhAABB bounds = result.mesh->localBounds();
  EXPECT_NEAR(bounds.max.z() - bounds.min.z(), 0.1f, 1e-4f);
  EXPECT_NEAR(bounds.max.x(), -bounds.min.x(), 0.05f) << "in the middle";
}

TEST(PhGeometryGraph, AnAssetHasTheNodesAndWhatItDeclares) {
  for (const char *type :
       {"GeometryMeshNode", "GeometryShapeNode", "GeometryTransformNode",
        "GeometryMergeNode", "GeometryBooleanNode", "GeometryExtrudeNode",
        "GeometryNoiseNode", "GeometrySetValueNode", "GeometryDeleteNode",
        "GeometryScatterNode", "GeometryCopyNode", "GeometryOutputNode",
        "GeometryNumberNode"}) {
    const auto *info = PhTypeRegistry::findType(type);
    ASSERT_TRUE(info) << type;
    EXPECT_TRUE(PhGraph::takesNode(PhGeometryGraphResource::kFamily, *info))
        << type;
    EXPECT_FALSE(PhGraph::takesNode("", *info)) << type;
    EXPECT_FALSE(PhGraph::takesNode("shader", *info)) << type;
  }

  Shape shape;
  shape.declare({"height (number 0..5) = 2: How tall it is"});
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(box, output);
  PhGeometryGraphResource asset;
  ASSERT_TRUE(asset.setModel(PhGraphArchive::saveGraph(shape.graph)));
  ASSERT_TRUE(asset.waitBuilt(std::chrono::seconds(10)));
  EXPECT_TRUE(asset.whole());
  EXPECT_TRUE(PhGeometryGraphResource::hasGeometry(asset.model()));
  EXPECT_FALSE(PhGeometryGraphResource::hasSolid(asset.model()));
  EXPECT_EQ(asset.status().severity, PhSeverity::Ok);
  const auto declared = asset.declared().getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(declared);
  ASSERT_EQ(declared->size(), 1u);
  auto entry = declared->front().getAs<Values>();
  ASSERT_TRUE(entry);
  EXPECT_EQ(entry->at("name").toString(), "height");
  EXPECT_EQ(entry->at("type").toString(), "number");
  EXPECT_EQ(entry->at("max").toDouble(), 5.0);
}

// ── On a node ────────────────────────────────────────────────────────────────

namespace {

struct Placed {
  PhScene3d scene;
  PhNode3d *node = scene.rootNode()->createChild("Shape");
  std::shared_ptr<PhMeshComponent3d> mesh =
      std::make_shared<PhMeshComponent3d>();
  std::shared_ptr<PhGeometryGraphComponent3d> component =
      std::make_shared<PhGeometryGraphComponent3d>();
  std::shared_ptr<PhGeometryGraphResource> asset =
      std::make_shared<PhGeometryGraphResource>();
  double now = 0.0;

  Placed() {
    node->addComponent(mesh);
    node->addComponent(component);
    component->setGraph(PhRef<PhGeometryGraphResource>(asset));
  }
  void show(const Shape &shape) {
    asset->setModel(PhGraphArchive::saveGraph(shape.graph));
  }
  // Frames until nothing is to come.
  std::shared_ptr<PhMesh3d> settled() {
    for (int i = 0; i < 1000; ++i) {
      scene.advanceContent(now += 0.01);
      if (!component->isWorking())
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_FALSE(component->isWorking());
    PhMesh3dResource *drawn = mesh->drawnMesh();
    return drawn ? drawn->mesh() : nullptr;
  }
};

} // namespace

TEST(PhGeometryGraphComponent, WhatItBreaksCanBeMovedPieceByPiece) {
  Shape shape;
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &fracture = shape.add<PhGeometryFractureNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  fracture.changePattern(&PhBreakPattern::kind, PhBreakKind::Bricks, "pattern");
  fracture.changePattern(&PhBreakPattern::brick, PhVector3f(0.5f, 0.5f, 1.0f),
                         "brick");
  shape.wire(box, fracture);
  shape.wire(fracture, output);
  Placed placed;
  EXPECT_FALSE(PhMeshModifierComponent3d::hasPieces(*placed.node));
  placed.show(shape);
  placed.settled();
  EXPECT_TRUE(PhMeshModifierComponent3d::hasPieces(*placed.node));
  const auto pieces = PhMeshModifierComponent3d::piecesOn(*placed.node);
  ASSERT_TRUE(pieces);
  // Two, and one between two halves.
  ASSERT_EQ(pieces->shapes.size(), 5u);
  for (const PhVector3f &place : pieces->places)
    EXPECT_NEAR(std::abs(place.y()), 0.25f, 1e-4f);
  // The same as long as it is.
  EXPECT_EQ(PhMeshModifierComponent3d::piecesOn(*placed.node), pieces);
}

TEST(PhGeometryGraphComponent, IsTheMeshOfItsNode) {
  Shape shape;
  shape.declare({"height (number) = 1"});
  auto &box = shape.add<PhGeometryShapeNode>();
  auto &extrude = shape.add<PhGeometryExtrudeNode>();
  auto &output = shape.add<PhGeometryOutputNode>();
  extrude.setWhere("normal.y > 0.5");
  extrude.setDistance(1.0f);
  shape.wire(box, extrude);
  shape.wire(extrude, output);

  Placed placed;
  placed.show(shape);
  auto drawn = placed.settled();
  ASSERT_TRUE(drawn);
  EXPECT_NEAR(drawn->localBounds().max.y(), 1.5f, 1e-5f);
  EXPECT_FALSE(placed.component->hasLiveContent());
  EXPECT_EQ(placed.component->status().severity, PhSeverity::Ok)
      << placed.component->status().message;

  // An edit of the graph is seen on it.
  extrude.setDistance(2.0f);
  placed.show(shape);
  EXPECT_TRUE(placed.component->hasLiveContent());
  EXPECT_NEAR(placed.settled()->localBounds().max.y(), 2.5f, 1e-5f);

  // One that is wrong leaves the last one there was.
  extrude.setWhere("normal.y >");
  placed.show(shape);
  drawn = placed.settled();
  ASSERT_TRUE(drawn);
  EXPECT_NEAR(drawn->localBounds().max.y(), 2.5f, 1e-5f);
  EXPECT_EQ(placed.component->status().severity, PhSeverity::Error);

  // And a value set on the node.
  extrude.setWhere("normal.y > 0.5");
  ASSERT_TRUE(extrude.exposeProperty("distance"));
  auto &number = shape.add<PhGeometryNumberNode>();
  number.setFormula("height");
  shape.wire(number, extrude, "distance", "value");
  placed.show(shape);
  EXPECT_NEAR(placed.settled()->localBounds().max.y(), 1.5f, 1e-5f);
  placed.component->setValue("height", PhVariant(4.0));
  EXPECT_NEAR(placed.settled()->localBounds().max.y(), 4.5f, 1e-5f);
  placed.component->setValue("height", PhVariant());
  EXPECT_NEAR(placed.settled()->localBounds().max.y(), 1.5f, 1e-5f);
}

TEST(PhGeometryGraphComponent, ChangesTheMeshThereIs) {
  Shape shape;
  auto &input = shape.add<PhGeometryMeshNode>();
  auto &transform = shape.add<PhGeometryTransformNode>();
  transform.setScale({2.0f, 2.0f, 2.0f});
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(input, transform);
  shape.wire(transform, output);

  Placed placed;
  placed.mesh->setMesh(
      PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
          PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1))));
  placed.show(shape);
  EXPECT_NEAR(placed.settled()->localBounds().max.x(), 1.0f, 1e-5f);
  placed.mesh->setMesh(
      PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
          PhPrimitiveMesh3d::makeBoxGeometry(3, 1, 1))));
  EXPECT_NEAR(placed.settled()->localBounds().max.x(), 3.0f, 1e-5f);
}

TEST(PhGeometryGraphComponent, FollowsTheSplineOfItsNode) {
  Shape shape;
  auto &spline = shape.add<PhGeometrySplineNode>();
  auto &sweep = shape.add<PhGeometrySweepNode>();
  sweep.setRadius(0.1f);
  auto &output = shape.add<PhGeometryOutputNode>();
  shape.wire(spline, sweep);
  shape.wire(sweep, output);

  Placed placed;
  placed.show(shape);
  placed.settled();
  EXPECT_FALSE(placed.component->status().message.empty())
      << "it says that there is none";

  placed.node->addComponent(std::make_shared<PhSplineComponent3d>());
  PhNode3d *last = nullptr;
  for (int i = 0; i < 3; ++i) {
    last = placed.node->createChild("Point");
    last->transform().setPosition({0.0f, 0.0f, static_cast<float>(i)});
    last->addComponent(std::make_shared<PhSplinePointComponent3d>());
  }
  auto drawn = placed.settled();
  ASSERT_TRUE(drawn);
  EXPECT_NEAR(drawn->localBounds().max.z(), 2.0f, 1e-3f);
  last->transform().setPosition({0.0f, 0.0f, 5.0f});
  EXPECT_NEAR(placed.settled()->localBounds().max.z(), 5.0f, 1e-3f);
  // Where the node itself is makes no difference.
  placed.node->transform().setPosition({9.0f, 0.0f, 0.0f});
  EXPECT_NEAR(placed.settled()->localBounds().max.x(), 0.1f, 1e-3f);
}

TEST(PhGeometryGraphComponent, NoFrameWaitsForIt) {
  // With the threads it is worked out on.
  PhEngine &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize());
  {
    Shape shape;
    auto &ball = shape.add<PhGeometryShapeNode>();
    ball.setShape(PhGeometryShape::Sphere);
    ball.setSegments(500);
    ball.setRows(250);
    auto &noise = shape.add<PhGeometryNoiseNode>();
    noise.setDetail(8);
    auto &output = shape.add<PhGeometryOutputNode>();
    shape.wire(ball, noise);
    shape.wire(noise, output);
    noise.setAmount(0.5f);
    const auto timeOf = [](auto &&what) {
      const auto started = std::chrono::steady_clock::now();
      what();
      return std::chrono::duration<double, std::milli>(
                 std::chrono::steady_clock::now() - started)
          .count();
    };
    double whole = timeOf([&] { shape.make(); });
    noise.setAmount(0.4f);
    whole = std::min(whole, timeOf([&] { shape.make(); }));

    Placed placed;
    placed.show(shape);
    ASSERT_TRUE(placed.settled());
    std::vector<double> frames;
    for (int i = 0; i < 40; ++i) {
      noise.setAmount(0.001f * static_cast<float>(i));
      placed.show(shape);
      frames.push_back(
          timeOf([&] { placed.scene.advanceContent(placed.now += 0.016); }));
      std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    std::ranges::sort(frames);
    std::cout << "one shape " << whole << " ms, a frame " << frames[20]
              << " ms, the longest " << frames.back() << " ms\n";
    EXPECT_LT(frames[20], whole * 0.25);
    const auto last = placed.settled();
    ASSERT_TRUE(last);
    noise.setAmount(0.039f);
    EXPECT_FLOAT_EQ(last->localBounds().max.y(),
                    shape.make().mesh->localBounds().max.y())
        << "it is of the last value";
  }
  engine.finalize();
}

// ── Parts of the project ─────────────────────────────────────────────────────

class PhGeometryParts : public PhGraphAssetsTest {};

TEST_F(PhGeometryParts, APartIsWhatIsInIt) {
  // A column of what is given: a repeat in an asset of its own.
  PhGraphScene part;
  part.graph().setFamily(PhShaderFunctionResource::kFamily);
  auto *in = add<PhGraphInputNode>(part);
  in->setParameters({"from (geometry)", "rise (number) = 1"});
  auto *begin = add<PhGeometryRepeatNode>(part);
  begin->setEach(PhGeometryEach::Times);
  begin->setTimes(3);
  auto *up = add<PhGeometryTransformNode>(part);
  ASSERT_TRUE(up->exposeProperty("translation"));
  auto *by = add<PhGeometryNumberNode>(part);
  by->setFormula("vec3(0, rise, 0)");
  auto *end = add<PhGeometryRepeatEndNode>(part);
  auto *out = add<PhGraphOutputNode>(part);
  out->setResults({"to (geometry)"});
  wire(part, in, "from", begin, "geometry");
  wire(part, begin, "geometry", up, "geometry");
  wire(part, by, "value", up, "translation");
  wire(part, up, "geometry", end, "geometry");
  wire(part, end, "geometry", out, "to");
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  const std::string path = "assets://Column.asset";
  ASSERT_TRUE(assets.createAsset("ShaderFunctionResource", path));
  ASSERT_TRUE(
      part.saveToFile(PhAssetServer::resolveSource(assets.assetByPath(path))));

  PhGraphScene whole;
  whole.graph().setFamily(PhGeometryGraphResource::kFamily);
  auto *box = add<PhGeometryShapeNode>(whole);
  auto *used = addPart(whole, path);
  auto *output = add<PhGeometryOutputNode>(whole);
  ASSERT_TRUE(eventually([&] { return used->findInput("from") != nullptr; }));
  wire(whole, box, "geometry", used, "from");
  wire(whole, used, "to", output, "geometry");

  PhGeometryMaker maker;
  PhGeometryMaker::Request request;
  request.model = std::make_shared<PhInlinedGraph>(phInlineParts(
      PhGraphArchive::saveGraph(whole.graph()), runServer().library()));
  auto result = maker.make(request);
  ASSERT_TRUE(result.mesh) << result.status.message;
  EXPECT_NEAR(result.mesh->localBounds().max.y(), 3.5f, 1e-4f);

  used->findInput("rise")->setValue(PhVariant(2.0));
  request.model = std::make_shared<PhInlinedGraph>(phInlineParts(
      PhGraphArchive::saveGraph(whole.graph()), runServer().library()));
  result = maker.make(request);
  EXPECT_NEAR(result.mesh->localBounds().max.y(), 6.5f, 1e-4f);
}
