#include <core/PhMeshModify.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include "PhShaderInputNodes.hpp"
#include "PhShaderLogicNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderObjectNodes.hpp"
#include "PhShaderSceneTesting.hpp"
#include "PhShaderSurfaceNode.hpp"
#include "PhShaderVectorNodes.hpp"

#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A graph that asks what the surface is of. What it says is held against the
// same written into the colours of the mesh's vertices, which every way of
// drawing it brings to the pixel.
namespace {

using Space = PhShaderTransformNode::Space;
using Kind = PhShaderTransformNode::Kind;
using Vertex = PhMesh3d::Vertex;

// A number from -1 to 1 as light that is never so dark that a picture's eight
// bits tell the least of it.
constexpr float kEach = 0.4f;
constexpr float kNone = 0.6f;

// The mesh with something of each vertex as its colour, by those.
template <typename Of>
std::shared_ptr<PhMesh3d> told(const PhMesh3d &mesh, const Of &of) {
  std::vector<Vertex> vertices(mesh.vertices().begin(), mesh.vertices().end());
  for (Vertex &vertex : vertices) {
    const PhVector3f value = of(vertex);
    vertex.color = PhColor(value.x() * kEach + kNone, value.y() * kEach + kNone,
                           value.z() * kEach + kNone, 1.0f);
  }
  auto made = std::make_shared<PhMesh3d>(mesh);
  made->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(Vertex)),
      uint32_t(vertices.size()));
  return made;
}
PhVector3f placeOf(const Vertex &vertex) { return vertex.position; }
PhVector3f normalOf(const Vertex &vertex) { return vertex.normal; }

std::shared_ptr<PhMesh3d> ball() {
  return PhPrimitiveMesh3d::makeSphereGeometry(0.6f, 64, 48);
}

// Turned, scaled unevenly, and the last two mirrored too.
struct Pose {
  PhVector3f turn;
  PhVector3f scale;
};
const std::array<Pose, 4> kPoses = {
    Pose{{0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}},
    Pose{{30.0f, 50.0f, -20.0f}, {0.6f, 1.3f, 0.9f}},
    Pose{{30.0f, 50.0f, -20.0f}, {-0.6f, 1.3f, 0.9f}},
    Pose{{-70.0f, 10.0f, 40.0f}, {-0.9f, -1.1f, -0.7f}}};

void pose(PhNode3d *node, const Pose &how) {
  node->setEulerAngles(how.turn);
  node->transform().setScale(how.scale);
}

class PhShaderObjectRender : public PhShaderSceneTest {
protected:
  PhNode3d *place(std::shared_ptr<PhMesh3d> mesh,
                  const PhVector3f &at = {0.0f, 0.9f, 0.0f}) {
    auto *node = show(resource(std::move(mesh)), material);
    node->transform().setPosition(at);
    return node;
  }

  // An output as what the pixel shines, by kEach and kNone.
  void shine(Drawing &drawing, PhGraphNode *node, const char *output,
             const char *offsetOf = nullptr, PhGraphNode *offset = nullptr) {
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
    auto *each = drawing.add<PhShaderMathNode>();
    each->setB(kEach);
    auto *more = drawing.add<PhShaderMathNode>();
    more->setOperation(PhShaderMathNode::Operation::Add);
    more->setB(kNone);
    drawing.wire(node, output, each, "a");
    drawing.wire(each, "out", more, "a");
    drawing.wire(more, "out", surface, "baseColor");
    if (offset)
      drawing.wire(offset, offsetOf, surface, "offset");
    compile(drawing);
    for (PhGraphNode *one :
         std::initializer_list<PhGraphNode *>{surface, each, more})
      drawing.graph.removeNode(one);
  }
  // The colours of the vertices as they are.
  void shineColors(PhGraphNode *offset = nullptr,
                   const char *offsetOf = nullptr, Drawing *in = nullptr) {
    Drawing own;
    Drawing &drawing = in ? *in : own;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
    auto *geometry = drawing.add<PhShaderGeometryNode>();
    drawing.wire(geometry, "vertexColor", surface, "baseColor");
    if (offset)
      drawing.wire(offset, offsetOf, surface, "offset");
    compile(drawing);
    drawing.graph.removeNode(surface);
    drawing.graph.removeNode(geometry);
  }

  // What an output is in the middle of the picture, on what lies at
  // (0, 0.3, 0).
  PhVector3f of(Drawing &drawing, PhGraphNode *node, const char *output) {
    shine(drawing, node, output);
    const PhImage drawn = picture();
    if (!drawn.isValid())
      return {};
    const PhColor seen = drawn.getPixel(kSize / 2, kSize / 2);
    const auto number = [](float value) {
      return (std::pow(value, 2.2f) - kNone) / kEach;
    };
    return {number(seen.r), number(seen.g), number(seen.b)};
  }

  std::shared_ptr<PhMeshCopiesComponent3d>
  copiesOf(std::shared_ptr<PhMesh3dResource> mesh) {
    auto copies = std::make_shared<PhMeshCopiesComponent3d>();
    auto *node = add("Copies");
    node->transform().setPosition({0.0f, 0.6f, 0.0f});
    node->addComponent(copies);
    copies->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    copies->setMaterials({material});
    copies->change(&PhMeshCopySettings::gridCount, PhVector3i(3, 1, 2),
                   "gridCount");
    copies->change(&PhMeshCopySettings::spacing, PhVector3f(1.0f, 1.0f, 1.0f),
                   "spacing");
    scene.advanceContent(0.01);
    return copies;
  }
};

#define EXPECT_VECTOR_NEAR(a, b, off)                                          \
  EXPECT_NEAR(((a) - PhVector3f(b)).norm(), 0.0f, off)                         \
      << (a).x() << ", " << (a).y() << ", " << (a).z()

} // namespace

// ── Writing it ───────────────────────────────────────────────────────────────

TEST(PhShaderObject, IsToldOnlyWhereAsked) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  EXPECT_FALSE(written(drawing).program.tellsObject);
  auto *object = drawing.add<PhShaderObjectNode>();
  drawing.wire(object, "local", surface, "offset");
  const auto source = written(drawing);
  EXPECT_TRUE(source.issues.empty()) << text(source.issues);
  EXPECT_TRUE(source.program.tellsObject);
  // The vertex shader gives what the other reads, whichever of them asks.
  for (const std::string &code : {source.code, source.offset.code})
    EXPECT_NE(code.find("#define PH_GRAPH_OBJECT 1"), std::string::npos);
}

TEST(PhShaderObject, AVertexHasNoSideAndNoPixelsBesideIt) {
  const auto told = [](PhShaderNode *node, const char *output,
                       Drawing &drawing) {
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    drawing.wire(node, output, surface, "offset");
    const auto issues = written(drawing).issues;
    return !issues.empty() && issues[0].node == node->id();
  };
  Drawing side, tangent;
  EXPECT_TRUE(told(side.add<PhShaderSideNode>(), "front", side));
  EXPECT_TRUE(told(tangent.add<PhShaderTangentNode>(), "tangent", tangent));
  for (const Space from : {Space::World, Space::Object, Space::Surface})
    for (const Space to : {Space::World, Space::Object, Space::Surface}) {
      Drawing drawing;
      auto *node = drawing.add<PhShaderTransformNode>();
      node->setFrom(from);
      node->setTo(to);
      EXPECT_EQ(told(node, "out", drawing),
                from != to && (from == Space::Surface || to == Space::Surface));
    }
}

// ── Drawing with it ──────────────────────────────────────────────────────────

TEST_F(PhShaderObjectRender, TellsWhereOnTheThingItIs) {
  Drawing drawing;
  auto *object = drawing.add<PhShaderObjectNode>();
  auto *geometry = drawing.add<PhShaderGeometryNode>();
  auto *turned = drawing.add<PhShaderTransformNode>();
  turned->setKind(Kind::Normal);
  drawing.wire(geometry, "normal", turned, "in");
  const PhImage empty = picture();
  for (const Pose &how : kPoses) {
    SCOPED_TRACE(how.scale.x());
    auto *node = place(told(*ball(), placeOf));
    pose(node, how);
    shineColors();
    const PhImage expected = picture();
    EXPECT_GT(between(empty, expected).far, 2000);
    shine(drawing, object, "local");
    EXPECT_EQ(between(expected, picture(), 3).far, 0);
    node->setActive(false);

    node = place(told(*ball(), normalOf));
    pose(node, how);
    shineColors();
    const PhImage normals = picture();
    shine(drawing, turned, "out");
    EXPECT_EQ(between(normals, picture(), 4).far, 0);
    node->setActive(false);
  }
}

// Several at once, and in copies: each is a thing of its own, moved or not.
TEST_F(PhShaderObjectRender, EveryWayItIsDrawnTellsTheSame) {
  const auto mesh = resource(
      told(*PhPrimitiveMesh3d::makeSphereGeometry(0.4f, 48, 32), placeOf));
  for (const bool moved : {false, true}) {
    SCOPED_TRACE(moved);
    Drawing drawing;
    auto *object = drawing.add<PhShaderObjectNode>();
    auto *up = drawing.add<PhShaderVector3Node>();
    up->setValue({0.0f, 0.2f, 0.0f});
    PhShaderNode *const offset = moved ? up : nullptr;
    const auto copies = copiesOf(mesh);
    const auto places = copies->readCopies();
    ASSERT_EQ(places.size(), 6u);
    shineColors(offset, "out", &drawing);
    const PhImage expected = picture();
    shine(drawing, object, "local", "out", offset);
    EXPECT_EQ(between(expected, picture(), 3).far, 0);
    // By where each is, against as many drawn by themselves.
    shine(drawing, object, "position", "out", offset);
    const PhImage positions = picture();
    EXPECT_GT(between(expected, positions).far, 2000);
    copies->node()->setActive(false);
    std::vector<PhNode3d *> each;
    for (const PhMeshCopy &one : places) {
      each.push_back(show(mesh, material));
      each.back()->transform().setPosition(
          {one.rows[3], one.rows[7], one.rows[11]});
    }
    EXPECT_EQ(between(positions, picture(), 2).far, 0);
    for (PhNode3d *node : each)
      node->setActive(false);
  }
}

TEST_F(PhShaderObjectRender, TellsWhereTheThingIsAndHowLarge) {
  auto *node = place(PhPrimitiveMesh3d::makeBoxGeometry(), {0.1f, 0.2f, -0.1f});
  pose(node, {{0.0f, 40.0f, 0.0f}, {0.8f, 0.5f, -0.9f}});
  Drawing drawing;
  auto *object = drawing.add<PhShaderObjectNode>();
  EXPECT_VECTOR_NEAR(of(drawing, object, "position"),
                     PhVector3f(0.1f, 0.2f, -0.1f), 0.02f);
  EXPECT_VECTOR_NEAR(of(drawing, object, "scale"), PhVector3f(0.8f, 0.5f, 0.9f),
                     0.02f);
}

// Along the thing's own up, and its shadow with it.
TEST_F(PhShaderObjectRender, MovesTheVerticesTheThingsOwnWay) {
  const auto bent = [](const PhVector3f &p) {
    return PhVector3f(p.x(), p.y() + p.x() * p.x(), p.z());
  };
  const auto mesh = PhMeshModify::subdivide(
      PhPrimitiveMesh3d::makeBoxGeometry(1.4f, 0.1f, 0.6f), 4, false);
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  surface->setRoughness(0.5f);
  surface->setMaxOffset(2.0f);
  auto *object = drawing.add<PhShaderObjectNode>();
  auto *split = drawing.add<PhShaderSplitNode>();
  auto *square = drawing.add<PhShaderMathNode>();
  auto *combine = drawing.add<PhShaderCombineNode>();
  auto *way = drawing.add<PhShaderTransformNode>();
  way->setKind(Kind::Direction);
  way->setFrom(Space::Object);
  way->setTo(Space::World);
  drawing.wire(object, "local", split, "in");
  drawing.wire(split, "x", square, "a");
  drawing.wire(split, "x", square, "b");
  drawing.wire(square, "out", combine, "y");
  drawing.wire(combine, "xyz", way, "in");
  drawing.wire(way, "out", surface, "offset");
  compile(drawing);
  for (const Pose &how : {kPoses[0], kPoses[1], kPoses[2]}) {
    SCOPED_TRACE(how.scale.x());
    const PhImage empty = picture();
    auto *node = show(resource(PhMeshModify::move(mesh, bent)), plain());
    node->transform().setPosition({0.0f, 0.8f, 0.0f});
    pose(node, how);
    const PhImage expected = picture();
    node->setActive(false);
    node = place(mesh, {0.0f, 0.8f, 0.0f});
    pose(node, how);
    const PhImage drawn = picture();
    node->setActive(false);
    EXPECT_GT(between(empty, expected).far, 1500);
    const auto off = between(expected, drawn);
    EXPECT_LT(off.mean, 1.0f);
    EXPECT_LT(off.far, kSize * kSize / 200);
  }
}

// Cut by where on the thing it is: the shadow has the holes of the thing.
TEST_F(PhShaderObjectRender, CutsItsShadowByWhereOnTheThingItIs) {
  material->setAlphaCutoff(0.5f);
  // No inner side to stand in for what is cut away.
  material->setDoubleSided(false);
  auto *node = place(told(*ball(), placeOf));
  pose(node, kPoses[1]);
  const auto cut = [&](bool byColor, bool cuts) {
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    auto *split = drawing.add<PhShaderSplitNode>();
    if (byColor)
      drawing.wire(drawing.add<PhShaderGeometryNode>(), "vertexColor", split,
                   "in");
    else
      drawing.wire(drawing.add<PhShaderObjectNode>(), "local", split, "in");
    auto *more = drawing.add<PhShaderCompareNode>();
    // The half that looks at the camera goes.
    more->setComparison(PhShaderCompareNode::Comparison::Less);
    more->setB(byColor ? kNone : 0.0f);
    drawing.wire(split, "x", more, "a");
    if (cuts)
      drawing.wire(more, "out", surface, "opacity");
    compile(drawing);
    EXPECT_EQ(bool(graph->program()->cutout), cuts);
    return picture();
  };
  const PhImage expected = cut(true, true);
  EXPECT_GT(between(expected, cut(true, false)).far, 1000);
  EXPECT_LT(between(expected, cut(false, true), 6).far, 20);
}

TEST_F(PhShaderObjectRender, TellsWhichSideIsSeen) {
  Drawing drawing;
  auto *side = drawing.add<PhShaderSideNode>();
  auto *node = place(PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f),
                     {0.0f, 0.3f, 0.0f});
  struct Seen {
    Pose how;
    bool front;
  };
  for (const auto &[how, front] :
       {Seen{{{0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}}, true},
        Seen{{{180.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}}, false},
        // Mirrored across itself, and upside down.
        Seen{{{0.0f, 0.0f, 0.0f}, {-1.0f, 1.0f, 1.0f}}, true},
        Seen{{{0.0f, 0.0f, 0.0f}, {1.0f, -1.0f, 1.0f}}, false}}) {
    SCOPED_TRACE(front);
    pose(node, how);
    EXPECT_NEAR(of(drawing, side, "front").x(), front ? 1.0f : 0.0f, 0.02f);
    EXPECT_VECTOR_NEAR(of(drawing, side, "normal"),
                       PhVector3f(0.0f, 1.0f, 0.0f), 0.02f);
  }
}

// The picture on a plane goes right along -x and down along z.
TEST_F(PhShaderObjectRender, TellsTheWaysOfTheTexture) {
  const auto plane = PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f);
  std::vector<Vertex> vertices(plane->vertices().begin(),
                               plane->vertices().end());
  for (Vertex &vertex : vertices)
    vertex.texCoord.x() = 1.0f - vertex.texCoord.x();
  auto mirrored = std::make_shared<PhMesh3d>(*plane);
  mirrored->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(Vertex)),
      uint32_t(vertices.size()));

  Drawing drawing;
  auto *tangent = drawing.add<PhShaderTangentNode>();
  auto *way = drawing.add<PhShaderVector3Node>();
  auto *out = drawing.add<PhShaderTransformNode>();
  out->setKind(Kind::Direction);
  out->setFrom(Space::Surface);
  out->setTo(Space::World);
  drawing.wire(way, "out", out, "in");
  auto *back = drawing.add<PhShaderTransformNode>();
  back->setKind(Kind::Direction);
  back->setFrom(Space::World);
  back->setTo(Space::Surface);
  drawing.wire(out, "out", back, "in");
  way->setValue({0.3f, -0.6f, 0.5f});
  for (const bool other : {false, true})
    for (const bool behind : {false, true}) {
      SCOPED_TRACE((other ? "mirrored" : "plain") +
                   std::string(behind ? ", from behind" : ""));
      auto *node = place(other ? mirrored : plane, {0.0f, 0.3f, 0.0f});
      // About z: what went along x goes the other way.
      if (behind)
        node->setEulerAngles({0.0f, 0.0f, 180.0f});
      const PhVector3f right(other != behind ? 1.0f : -1.0f, 0.0f, 0.0f);
      const PhVector3f up(0.0f, 0.0f, -1.0f);
      const PhVector3f normal(0.0f, behind ? -1.0f : 1.0f, 0.0f);
      EXPECT_VECTOR_NEAR(of(drawing, tangent, "tangent"), right, 0.02f);
      EXPECT_VECTOR_NEAR(of(drawing, tangent, "bitangent"), up, 0.02f);
      EXPECT_VECTOR_NEAR(of(drawing, out, "out"),
                         right * 0.3f - up * 0.6f + normal * 0.5f, 0.02f);
      EXPECT_VECTOR_NEAR(of(drawing, back, "out"), way->value(), 0.02f);
      node->setActive(false);
    }
}

// There and back again, whatever is asked for and however it stands.
TEST_F(PhShaderObjectRender, ComesBackFromTheThingsOwnSpace) {
  auto *node = place(PhPrimitiveMesh3d::makeBoxGeometry(), {0.1f, 0.2f, -0.1f});
  pose(node, kPoses[2]);
  const PhVector3f value(0.36f, -0.48f, 0.8f);
  for (const Kind kind : {Kind::Position, Kind::Direction, Kind::Normal}) {
    SCOPED_TRACE(int(kind));
    Drawing drawing;
    auto *into = drawing.add<PhShaderTransformNode>();
    into->setIn(value);
    into->setKind(kind);
    auto *from = drawing.add<PhShaderTransformNode>();
    from->setKind(kind);
    from->setFrom(Space::Object);
    from->setTo(Space::World);
    drawing.wire(into, "out", from, "in");
    EXPECT_VECTOR_NEAR(of(drawing, from, "out"), value, 0.02f);
  }
}

// Kept with the shader: what is read back is given the matrix, too.
TEST_F(PhShaderObjectRender, IsToldWithoutTheCompilerToo) {
  auto *node = place(ball());
  pose(node, kPoses[1]);
  Drawing drawing;
  auto *object = drawing.add<PhShaderObjectNode>();
  shine(drawing, object, "local");
  const PhImage made = picture();
  const std::string file =
      PhFilePath::toUtf8(project.path / "Local.shadergraph");
  ASSERT_TRUE(graph->saveSource(file));
  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  providers.remove(PhShaderGraphCompiler::kKind, "shadercross");
  auto shipped = std::make_shared<PhShaderGraphResource>();
  shipped->loadSource(file);
  shipped->setId(graph->id());
  shipped->load();
  EXPECT_TRUE(shipped->waitBuilt(30s));
  providers.add<PhShaderGraphCompiler>(
      std::make_shared<PhShaderCross>(bundle()));
  ASSERT_TRUE(shipped->program()) << shipped->status().message;
  EXPECT_TRUE(shipped->program()->tellsObject);
  material->setGraph(PhRef<PhShaderGraphResource>(shipped));
  EXPECT_EQ(between(made, picture(), 0).far, 0);
}
