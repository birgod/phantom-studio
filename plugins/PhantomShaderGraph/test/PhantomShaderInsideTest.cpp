#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <scene/3d/components/PhFogComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include "PhShaderInputNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderSceneTesting.hpp"
#include "PhShaderSurfaceNode.hpp"
#include "PhShaderTextureNodes.hpp"

#include <memory>
#include <string>

#include <gtest/gtest.h>

// A graph's surface that light goes through or into, held against the PBR
// material's, whose own tests say that it is right.
namespace {

using AntiAliasing = PhCameraComponent3d::AntiAliasing;

const PhColor kFlesh(0.8f, 0.6f, 0.5f, 1.0f);

class PhShaderInsideRender : public PhShaderSceneTest {
protected:
  PhShaderInsideRender() { smoothEdges = false; }

  void SetUp() override {
    PhShaderSceneTest::SetUp();
    if (!_engineReady)
      return;
    // Things to be seen through a pane, of which one stands before it.
    glowing({0.5f, 0.8f, 0.5f}, {-0.5f, 0.4f, 1.0f}, {1.0f, 0.2f, 0.1f, 1.0f});
    glowing({0.6f, 0.5f, 0.3f}, {0.7f, 0.9f, 1.6f}, {0.1f, 0.4f, 1.0f, 1.0f});
    glowing({0.2f, 0.2f, 0.2f}, {0.3f, 0.6f, -1.2f}, {0.2f, 1.0f, 0.3f, 1.0f});
  }

  void glowing(const PhVector3f &sides, const PhVector3f &at,
               const PhColor &color) {
    auto look = std::make_shared<PhUnlitMaterial3dResource>();
    look->setBaseColor(color);
    show(resource(PhPrimitiveMesh3d::makeBoxGeometry(sides.x(), sides.y(),
                                                     sides.z())),
         look)
        ->transform()
        .setPosition(at);
  }

  PhCameraComponent3d *camera() { return scene.runtimeCamera(); }

  // The same thing with one look and with the other, then neither.
  struct Pictures {
    PhImage without;
    PhImage pbr;
    PhImage graph;
  };
  Pictures both(std::shared_ptr<PhPbrMaterial3dResource> pbr,
                const PhVector3f &sides, const PhVector3f &at,
                bool asCopies = false) {
    Pictures drawn;
    drawn.without = picture();
    const auto with = [&](std::shared_ptr<PhSurfaceMaterial3dResource> look) {
      auto mesh = resource(
          PhPrimitiveMesh3d::makeBoxGeometry(sides.x(), sides.y(), sides.z()));
      PhNode3d *node = nullptr;
      if (asCopies) {
        node = add("Copies");
        auto copies = std::make_shared<PhMeshCopiesComponent3d>();
        copies->setMesh(PhRef<PhMesh3dResource>(mesh));
        copies->setMaterials({std::move(look)});
        copies->change(&PhMeshCopySettings::gridCount, PhVector3i(1, 1, 1),
                       "gridCount");
        node->addComponent(copies);
        scene.advanceContent(0.01);
      } else {
        node = show(mesh, std::move(look));
      }
      node->transform().setPosition(at);
      PhImage image = picture();
      node->setActive(false);
      return image;
    };
    drawn.pbr = with(std::move(pbr));
    drawn.graph = with(material);
    return drawn;
  }

  static void expectSame(const Pictures &drawn, const std::string &name) {
    SCOPED_TRACE(name);
    ASSERT_TRUE(drawn.pbr.isValid() && drawn.graph.isValid());
    EXPECT_GT(between(drawn.without, drawn.pbr).far, 1000) << "it is seen";
    const Difference off = between(drawn.pbr, drawn.graph, 2);
    EXPECT_LT(off.mean, 0.2f);
    EXPECT_LE(off.far, 8);
  }

  // A pane the light goes through, by the graph and by the PBR material.
  struct Glass {
    Drawing drawing;
    PhShaderSurfaceNode *surface = drawing.add<PhShaderSurfaceNode>();
    std::shared_ptr<PhPbrMaterial3dResource> pbr =
        std::make_shared<PhPbrMaterial3dResource>();

    Glass() {
      roughness(0.1f);
      weight(1.0f);
      thickness(0.4f);
      const PhColor base(0.9f, 0.8f, 0.7f, 1.0f);
      surface->setBaseColor(base);
      pbr->setBaseColor(base);
    }
    void roughness(float v) {
      surface->setRoughness(v);
      pbr->setSpecularRoughness(v);
    }
    void weight(float v) {
      surface->setTransmissionWeight(v);
      pbr->setTransmissionWeight(v);
    }
    void thickness(float v) {
      surface->setThickness(v);
      pbr->setGeometryThickness(v);
    }
    void tint(const PhColor &color, float depth) {
      surface->setTransmissionColor(color);
      pbr->setTransmissionColor(color);
      surface->setTransmissionDepth(depth);
      pbr->setTransmissionDepth(depth);
    }
  };
  Pictures pane(const Glass &glass, bool asCopies = false) {
    compile(glass.drawing);
    return both(glass.pbr, {2.4f, 1.6f, 0.1f}, {0.0f, 0.8f, 0.0f}, asCopies);
  }

  // Wax the light goes into, likewise.
  struct Wax {
    Drawing drawing;
    PhShaderSurfaceNode *surface = drawing.add<PhShaderSurfaceNode>();
    std::shared_ptr<PhPbrMaterial3dResource> pbr =
        std::make_shared<PhPbrMaterial3dResource>();

    Wax() {
      surface->setBaseColor(kFlesh);
      pbr->setBaseColor(kFlesh);
      surface->setRoughness(0.6f);
      pbr->setSpecularRoughness(0.6f);
      surface->setSubsurfaceWeight(1.0f);
      pbr->setSubsurfaceWeight(1.0f);
      surface->setSubsurfaceColor(kFlesh);
      pbr->setSubsurfaceColor(kFlesh);
      surface->setSubsurfaceRadius(0.2f);
      pbr->setSubsurfaceRadius(0.2f);
    }
  };
  Pictures block(const Wax &wax, bool asCopies = false) {
    compile(wax.drawing);
    return both(wax.pbr, {1.6f, 1.0f, 1.0f}, {0.0f, 0.5f, 0.0f}, asCopies);
  }
};

} // namespace

TEST(PhShaderInside, TakesTheRoomOfTextures) {
  const auto textures = [](int count, bool through) {
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    if (through)
      surface->setTransmissionWeight(1.0f);
    else
      surface->setSubsurfaceWeight(1.0f);
    PhShaderNode *sum = drawing.add<PhShaderFloatNode>();
    for (int i = 0; i < count; ++i) {
      auto *texture = drawing.add<PhShaderTextureNode>();
      texture->setTexture("texture" + std::to_string(i));
      auto *next = drawing.add<PhShaderMathNode>();
      drawing.wire(sum, "out", next, "a");
      drawing.wire(texture, "color", next, "b");
      sum = next;
    }
    drawing.wire(sum, "out", surface, "baseColor");
    return text(written(drawing).issues);
  };
  EXPECT_EQ(textures(9, true), "");
  EXPECT_NE(textures(10, true).find("at most 9 textures"), std::string::npos)
      << textures(10, true);
  EXPECT_EQ(textures(10, false), "");
  EXPECT_NE(textures(11, false).find("at most 10 textures"), std::string::npos)
      << textures(11, false);
}

TEST(PhShaderInside, OnlyAPbrSurfaceHasOneOfThem) {
  const auto program = [](auto shading, float through, float into) {
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setShading(shading);
    surface->setTransmissionWeight(through);
    surface->setSubsurfaceWeight(into);
    return written(drawing).program;
  };
  using Shading = PhShaderSurfaceNode::Shading;
  const auto plain = program(Shading::Pbr, 0.0f, 0.0f);
  EXPECT_FALSE(plain.transmits || plain.scatters || plain.tellsView);
  const auto glass = program(Shading::Pbr, 0.5f, 0.0f);
  EXPECT_TRUE(glass.transmits && !glass.scatters && glass.tellsView);
  const auto wax = program(Shading::Pbr, 0.0f, 0.5f);
  EXPECT_TRUE(!wax.transmits && wax.scatters && wax.tellsView);
  const auto both = program(Shading::Pbr, 0.5f, 0.5f);
  EXPECT_TRUE(both.transmits && !both.scatters);
  for (const auto shading : {Shading::Unlit, Shading::Custom}) {
    const auto other = program(shading, 0.5f, 0.5f);
    EXPECT_FALSE(other.transmits || other.scatters);
  }
}

TEST_F(PhShaderInsideRender, LightGoesThroughAsThePbrMaterial) {
  Glass glass;
  expectSame(pane(glass), "clear");
  EXPECT_TRUE(material->isTransparent());
  EXPECT_TRUE(material->replacesWhatIsBehind());
  EXPECT_FALSE(material->scattersLight());
  glass.roughness(0.5f);
  glass.tint(PhColor(0.3f, 0.9f, 0.6f, 1.0f), 0.3f);
  expectSame(pane(glass), "frosted and tinted");
  glass.weight(0.6f);
  expectSame(pane(glass, true), "copies");
}

TEST_F(PhShaderInsideRender, HowItIsSeenThroughGoesByTheViewToo) {
  Glass glass;
  glass.roughness(0.3f);
  camera()->setAntiAliasing(AntiAliasing::MSAA4x);
  expectSame(pane(glass), "multisampled");
  camera()->setAntiAliasing(AntiAliasing::None);
  auto fog = std::make_shared<PhFogComponent3d>();
  fog->setDensity(0.15f);
  fog->setColor(PhColor(0.3f, 0.8f, 0.5f, 1.0f));
  auto *air = add("Fog");
  air->addComponent(fog);
  expectSame(pane(glass), "in fog");
  air->setActive(false);
  camera()->setOrthographic(-2.0f, 2.0f, -2.0f, 2.0f, 0.1f, 100.0f);
  expectSame(pane(glass), "without perspective");
}

// Transparent it goes by its opacity too, and one that only adds its light has
// nothing go through.
TEST_F(PhShaderInsideRender, BlendsAsThePbrMaterial) {
  Glass glass;
  const auto see = [&](const std::string &name) {
    glass.surface->setOpacity(0.4f);
    PhColor base = glass.surface->baseColor();
    base.a = 0.4f;
    glass.pbr->setBaseColor(base);
    expectSame(pane(glass), name);
  };
  see("the opacity does not count");
  glass.pbr->setTransparent(true);
  material->setTransparent(true);
  see("transparent");
  glass.pbr->setAdditive(true);
  material->setAdditive(true);
  see("additive");
  EXPECT_FALSE(material->replacesWhatIsBehind());
}

TEST_F(PhShaderInsideRender, LightGoesIntoItAsThePbrMaterial) {
  Wax wax;
  const Pictures drawn = block(wax);
  expectSame(drawn, "wax");
  EXPECT_TRUE(material->scattersLight());
  EXPECT_FALSE(material->isTransparent());
  // It is not only as it would be without.
  wax.surface->setSubsurfaceWeight(0.0f);
  compile(wax.drawing);
  auto matt = both(wax.pbr, {1.6f, 1.0f, 1.0f}, {0.0f, 0.5f, 0.0f});
  EXPECT_GT(between(matt.graph, drawn.graph, 4).far, 300) << "nothing spread";
  wax.surface->setSubsurfaceWeight(0.7f);
  wax.pbr->setSubsurfaceWeight(0.7f);
  const PhColor scale(0.3f, 0.6f, 1.0f, 1.0f);
  wax.surface->setSubsurfaceRadiusScale(scale);
  wax.pbr->setSubsurfaceRadiusScale(scale);
  expectSame(block(wax, true), "copies");
  camera()->setAntiAliasing(AntiAliasing::MSAA4x);
  expectSame(block(wax), "multisampled");
}

// The weight by a pattern: as glass where it is 1, and as if it had none where
// it is 0.
TEST_F(PhShaderInsideRender, AWeightThatIsWiredInSaysWhere) {
  Glass glass;
  auto *amount = glass.drawing.add<PhShaderFloatNode>();
  amount->setParameter("amount");
  amount->setValue(1.0f);
  glass.drawing.wire(amount, "out", glass.surface, "transmissionWeight");
  glass.surface->setTransmissionWeight(0.0f);
  expectSame(pane(glass), "all of it");
  material->setValue("amount", PhVariant(0.0));
  glass.pbr->setTransmissionWeight(0.0f);
  expectSame(pane(glass), "none of it");
}

// Kept with the shader, as an exported project has it.
TEST_F(PhShaderInsideRender, IsAsItWasWithoutTheCompiler) {
  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  Glass glass;
  Wax wax;
  for (const bool through : {true, false}) {
    SCOPED_TRACE(through);
    const auto drawn = [&] {
      return both(through ? glass.pbr : wax.pbr, {1.6f, 1.0f, 0.3f},
                  {0.0f, 0.5f, 0.0f});
    };
    material->setGraph(PhRef<PhShaderGraphResource>(graph));
    compile(through ? glass.drawing : wax.drawing);
    const PhImage made = drawn().graph;
    const std::string file =
        PhFilePath::toUtf8(project.path / "Inside.shadergraph");
    ASSERT_TRUE(graph->saveSource(file));
    providers.remove(PhShaderGraphCompiler::kKind, "shadercross");
    auto shipped = std::make_shared<PhShaderGraphResource>();
    shipped->loadSource(file);
    shipped->setId(graph->id());
    shipped->load();
    EXPECT_TRUE(shipped->waitBuilt(30s));
    providers.add<PhShaderGraphCompiler>(
        std::make_shared<PhShaderCross>(bundle()));
    ASSERT_TRUE(shipped->program()) << shipped->status().message;
    EXPECT_EQ(shipped->program()->transmits, through);
    EXPECT_EQ(shipped->program()->scatters, !through);
    material->setGraph(PhRef<PhShaderGraphResource>(shipped));
    EXPECT_EQ(between(made, drawn().graph, 0).far, 0);
  }
}
