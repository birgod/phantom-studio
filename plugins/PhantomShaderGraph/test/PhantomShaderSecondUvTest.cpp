#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include "PhShaderInputNodes.hpp"
#include "PhShaderLogicNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderObjectNodes.hpp"
#include "PhShaderSceneTesting.hpp"
#include "PhShaderSurfaceNode.hpp"
#include "PhShaderVectorNodes.hpp"

#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A graph that goes by a mesh's second texture coordinates. What it draws is
// held against the same graph by the first ones, on a mesh that has them there.
namespace {

using Vertex = PhMesh3d::Vertex;

// The mesh with its coordinates as the second ones, and others as the first.
std::shared_ptr<PhMesh3d> bySecond(const PhMesh3d &mesh) {
  std::vector<Vertex> vertices(mesh.vertices().begin(), mesh.vertices().end());
  std::vector<PhVector2f> second;
  for (Vertex &vertex : vertices) {
    second.push_back(vertex.texCoord);
    vertex.texCoord = {1.0f - vertex.texCoord.y(), 0.3f};
  }
  auto made = std::make_shared<PhMesh3d>(mesh);
  made->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(Vertex)),
      uint32_t(vertices.size()));
  made->setSecondTexCoords(std::move(second));
  return made;
}

std::shared_ptr<PhMesh3d> ball() {
  return PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 64, 48);
}

// What of the graph goes by the coordinates, and what else it asks for.
struct Reads {
  const char *name;
  bool offset = false;
  bool opacity = false;
  bool object = false;
};
constexpr Reads kReads[] = {{"colour"},
                            {"offset", true},
                            {"holes", false, true},
                            {"moved holes", true, true},
                            {"object", false, false, true},
                            {"all", true, true, true}};

class PhShaderSecondUvRender : public PhShaderSceneTest {
protected:
  PhShaderSecondUvRender() { smoothEdges = false; }

  void draw(const Reads &reads, int uvSet) {
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setMaxOffset(1.0f);
    auto *uv = drawing.add<PhShaderUvNode>();
    uv->setUvSet(uvSet);
    auto *split = drawing.add<PhShaderSplitNode>();
    drawing.wire(uv, "uv", split, "in");
    auto *color = drawing.add<PhShaderCombineNode>();
    drawing.wire(split, "x", color, "x");
    drawing.wire(split, "y", color, "y");
    drawing.wire(color, "xyz", surface, "baseColor");
    if (reads.offset) {
      auto *high = drawing.add<PhShaderMathNode>();
      high->setB(0.4f);
      drawing.wire(split, "x", high, "a");
      auto *up = drawing.add<PhShaderCombineNode>();
      drawing.wire(high, "out", up, "y");
      drawing.wire(up, "xyz", surface, "offset");
    }
    if (reads.opacity) {
      auto *there = drawing.add<PhShaderCompareNode>();
      there->setComparison(PhShaderCompareNode::Comparison::Less);
      there->setB(0.6f);
      drawing.wire(split, "x", there, "a");
      drawing.wire(there, "out", surface, "opacity");
    }
    if (reads.object) {
      auto *place = drawing.add<PhShaderSplitNode>();
      drawing.wire(drawing.add<PhShaderObjectNode>(), "position", place, "in");
      drawing.wire(place, "x", color, "z");
    }
    material->setAlphaCutoff(reads.opacity ? 0.5f : 0.0f);
    compile(drawing);
    EXPECT_EQ(graph->program()->tellsSecondUv, uvSet == 1);
    EXPECT_EQ(bool(graph->program()->offset), reads.offset);
    EXPECT_EQ(bool(graph->program()->cutout), reads.opacity);
  }

  // As the graph by the first coordinates has `first` look, it has `second` by
  // the second ones.
  void expectSame(PhNode3d *first, PhNode3d *second) {
    second->setActive(false);
    for (const Reads &reads : kReads) {
      SCOPED_TRACE(reads.name);
      first->setActive(false);
      draw(reads, 0);
      const PhImage without = picture();
      first->setActive(true);
      const PhImage expected = picture();
      first->setActive(false);
      second->setActive(true);
      const PhImage wrong = picture();
      draw(reads, 1);
      const PhImage drawn = picture();
      second->setActive(false);
      EXPECT_GT(between(without, expected).far, 1000) << "it is seen";
      if (!same)
        EXPECT_GT(between(expected, wrong).far, 500) << "the two are apart";
      EXPECT_EQ(between(expected, drawn, 1).far, 0);
    }
  }
  // Both have the same coordinates, so that either set gives the same.
  bool same = false;

  void hold(PhNode3d *in, std::shared_ptr<PhMesh3dResource> mesh,
            const PhVector3f &at) {
    auto *node = in->addChild(std::make_unique<PhNode3d>("One"));
    node->transform().setPosition(at);
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::move(mesh)));
    node->addComponent(std::move(shape));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({material});
    node->addComponent(std::move(renderer));
  }
  // Several with the same mesh, in one node.
  PhNode3d *several(std::shared_ptr<PhMesh3d> mesh, bool asCopies) {
    auto *all = add("Several");
    all->transform().setPosition({0.0f, 0.6f, 0.0f});
    const auto shape = resource(std::move(mesh));
    if (asCopies) {
      auto copies = std::make_shared<PhMeshCopiesComponent3d>();
      all->addComponent(copies);
      copies->setMesh(PhRef<PhMesh3dResource>(shape));
      copies->setMaterials({material});
      copies->change(&PhMeshCopySettings::gridCount, PhVector3i(2, 1, 1),
                     "gridCount");
      copies->change(&PhMeshCopySettings::spacing, PhVector3f(1.2f, 1.0f, 1.0f),
                     "spacing");
      scene.advanceContent(0.01);
      return all;
    }
    for (const float x : {-0.6f, 0.6f})
      hold(all, shape, {x, 0.0f, 0.0f});
    return all;
  }
  PhNode3d *one(std::shared_ptr<PhMesh3d> mesh) {
    auto *node = show(resource(std::move(mesh)), material);
    node->transform().setPosition({0.0f, 0.6f, 0.0f});
    return node;
  }
};

} // namespace

TEST(PhShaderSecondUv, IsToldOnlyWhereAsked) {
  for (const int set : {0, 1}) {
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    auto *uv = drawing.add<PhShaderUvNode>();
    uv->setUvSet(set);
    drawing.wire(uv, "uv", surface, "roughness");
    const auto source = written(drawing);
    EXPECT_EQ(text(source.issues), "");
    EXPECT_EQ(source.program.tellsSecondUv, set == 1);
    EXPECT_EQ(source.code.find("at.secondUv") != std::string::npos, set == 1);
  }
}

TEST_F(PhShaderSecondUvRender, OneThing) {
  expectSame(one(ball()), one(bySecond(*ball())));
}

TEST_F(PhShaderSecondUvRender, SeveralOfOneMesh) {
  expectSame(several(ball(), false), several(bySecond(*ball()), false));
}

TEST_F(PhShaderSecondUvRender, Copies) {
  expectSame(several(ball(), true), several(bySecond(*ball()), true));
}

// The first are taken for a mesh that has no others, beside one that has.
TEST_F(PhShaderSecondUvRender, AMeshWithoutHasTheFirst) {
  same = true;
  expectSame(one(ball()), one(ball()));
  same = false;
  const auto two = [&](bool second) {
    auto *both = add("Both");
    const auto put = [&](std::shared_ptr<PhMesh3d> mesh, float x) {
      hold(both, resource(std::move(mesh)), {x, 0.6f, 0.0f});
    };
    put(ball(), -0.6f);
    put(second ? bySecond(*ball()) : ball(), 0.6f);
    return both;
  };
  expectSame(two(false), two(true));
}

// A projector's picture falls on what the second coordinates moved.
TEST_F(PhShaderSecondUvRender, AProjectorReachesIt) {
  auto *node = add("Projector");
  node->transform().setPosition({0.0f, 5.0f, 0.0f});
  node->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.01f));
  auto projector = std::make_shared<PhProjectorComponent3d>();
  projector->setShadingMode(PhProjectorComponent3d::ShadingMode::Decal);
  projector->setPerspective(40.0f, 0.1f, 100.0f);
  auto image = std::make_shared<PhImage>(4, 4, PhPixelFormat::RGBA8);
  for (int i = 0; i < 16; ++i) {
    const uint8_t pixel[4] = {uint8_t(i % 2 * 255), 255, 0, 255};
    std::memcpy(image->data() + i * 4, pixel, 4);
  }
  auto light = std::make_shared<PhImageTextureResource>();
  light->setImage(image);
  light->prepareGpuResources();
  projector->setTexture(PhRef<PhTextureResource>(light));
  node->addComponent(projector);
  expectSame(one(ball()), one(bySecond(*ball())));
}

// Kept with the shader, as an exported project has it.
TEST_F(PhShaderSecondUvRender, IsToldWithoutTheCompilerToo) {
  one(bySecond(*ball()));
  draw({"all", true, true, true}, 1);
  const PhImage made = picture();
  const std::string file =
      PhFilePath::toUtf8(project.path / "Second.shadergraph");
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
  EXPECT_TRUE(shipped->program()->tellsSecondUv);
  material->setGraph(PhRef<PhShaderGraphResource>(shipped));
  EXPECT_EQ(between(made, picture(), 0).far, 0);
}
