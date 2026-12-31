#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/components/PhDecalComponent3d.hpp>
#include <scene/3d/components/PhEnvironmentComponent3d.hpp>
#include <scene/3d/components/PhUvCameraComponent3d.hpp>
#include "PhShaderInputNodes.hpp"
#include "PhShaderLightNodes.hpp"
#include "PhShaderLogicNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderObjectNodes.hpp"
#include "PhShaderSceneTesting.hpp"
#include "PhShaderSurfaceNode.hpp"
#include "PhShaderTextureNodes.hpp"

#include <cmath>
#include <memory>
#include <string>

#include <gtest/gtest.h>

// A graph that says what a surface gives back of each light, held against what
// the scene's lights are and against the shading it has otherwise.
namespace {

using Shading = PhShaderSurfaceNode::Shading;

size_t countOf(const std::string &in, const std::string &what) {
  size_t count = 0;
  for (size_t at = in.find(what); at != std::string::npos;
       at = in.find(what, at + 1))
    ++count;
  return count;
}

PhShaderSurfaceNode *custom(Drawing &drawing) {
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(Shading::Custom);
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  return surface;
}

PhShaderMathNode *times(Drawing &drawing, PhGraphNode *a, const char *outA,
                        PhGraphNode *b, const char *outB) {
  auto *product = drawing.add<PhShaderMathNode>();
  drawing.wire(a, outA, product, "a");
  drawing.wire(b, outB, product, "b");
  return product;
}

class PhShaderLightRender : public PhShaderSceneTest {
protected:
  PhNode3d *floor = nullptr;

  void SetUp() override {
    PhShaderSceneTest::SetUp();
    if (!_engineReady)
      return;
    floor = show(resource(PhPrimitiveMesh3d::makePlaneGeometry(4.0f, 4.0f)),
                 material);
    floor->transform().setPosition({0.0f, 0.3f, 0.0f});
  }

  // The light in the middle of the picture: of the floor at x = z = 0.
  PhVector3f middle() {
    const PhImage drawn = picture();
    if (!drawn.isValid())
      return {};
    const PhColor seen = drawn.getPixel(kSize / 2, kSize / 2);
    return {std::pow(seen.r, 2.2f), std::pow(seen.g, 2.2f),
            std::pow(seen.b, 2.2f)};
  }
  // Of one that gives back just what an output is.
  PhVector3f of(Drawing &drawing, PhGraphNode *node, const char *output) {
    auto *surface = custom(drawing);
    surface->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    drawing.wire(node, output, surface, "lighting");
    compile(drawing);
    drawing.graph.removeNode(surface);
    return middle();
  }
  PhNode3d *lamp(const PhVector3f &from, const PhColor &color,
                 PhLightComponent3d::LightType type =
                     PhLightComponent3d::LightType::Directional) {
    auto *node = add("Lamp");
    node->transform().setPosition(from);
    node->transform().lookAt(PhVector3f(0.0f, 0.3f, 0.0f));
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(type);
    light->setColor(color);
    node->addComponent(light);
    return node;
  }
};

} // namespace

// ── Writing it ───────────────────────────────────────────────────────────────

TEST(PhShaderLight, IsKnownInTheLightingAlone) {
  const auto told = [](Shading shading, const char *into, PhShaderNode *node,
                       const char *output, Drawing &drawing) {
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setShading(shading);
    drawing.wire(node, output, surface, into);
    const auto issues = written(drawing).issues;
    EXPECT_TRUE(issues.empty() || issues[0].node == node->id());
    return issues.empty() ? std::string() : issues[0].message;
  };
  const auto light = [&](Shading shading, const char *into) {
    Drawing drawing;
    return told(shading, into, drawing.add<PhShaderLightNode>(), "facing",
                drawing);
  };
  EXPECT_EQ(light(Shading::Custom, "lighting"), "");
  for (const char *into : {"baseColor", "emission", "opacity", "offset"})
    EXPECT_TRUE(light(Shading::Custom, into).starts_with("Only what goes"))
        << into;
  EXPECT_TRUE(light(Shading::Pbr, "lighting").starts_with("Only what goes"));
  EXPECT_TRUE(light(Shading::Unlit, "lighting").starts_with("Only what goes"));

  const auto ambient = [&](Shading shading, const char *into) {
    Drawing drawing;
    return told(shading, into, drawing.add<PhShaderAmbientLightNode>(), "light",
                drawing);
  };
  EXPECT_EQ(ambient(Shading::Custom, "emission"), "");
  EXPECT_EQ(ambient(Shading::Custom, "lighting"), "");
  EXPECT_EQ(ambient(Shading::Pbr, "emission"), "");
  EXPECT_NE(ambient(Shading::Unlit, "emission"), "");
  EXPECT_NE(ambient(Shading::Pbr, "offset"), "");
}

// For each light only what goes by the light; a texture is read once.
TEST(PhShaderLight, WhatIsTheSameForAllIsWorkedOutOnce) {
  Drawing drawing;
  auto *surface = custom(drawing);
  auto *light = drawing.add<PhShaderLightNode>();
  auto *texture = drawing.add<PhShaderTextureNode>();
  auto *ramp = drawing.add<PhShaderTextureNode>();
  ramp->setTexture("ramp");
  drawing.wire(light, "facing", ramp, "uv");
  auto *lit = times(drawing, texture, "color", ramp, "color");
  drawing.wire(times(drawing, lit, "out", light, "color"), "out", surface,
               "lighting");
  // And it is there after them, too.
  drawing.wire(texture, "color", surface, "emission");
  const auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  const std::string &code = source.code;
  const size_t loop = code.find("for (int phIndex");
  ASSERT_NE(loop, std::string::npos);
  EXPECT_EQ(countOf(code, "phTexture0.Sample("), 1u);
  EXPECT_LT(code.find("phTexture0.Sample("), loop);
  EXPECT_EQ(countOf(code, "phTexture1.Sample("), 1u);
  EXPECT_GT(code.find("phTexture1.Sample("), loop);
}

// A shadow is of what is there for the light, which no light says.
TEST(PhShaderLight, AnOpacityByTheLightAllRoundLeavesTheShadowWhole) {
  Drawing drawing;
  auto *surface = custom(drawing);
  drawing.wire(drawing.add<PhShaderAmbientLightNode>(), "open", surface,
               "opacity");
  const auto source = written(drawing);
  EXPECT_TRUE(source.issues.empty()) << text(source.issues);
  EXPECT_TRUE(source.cutout.code.empty());
}

// ── Drawing with it ──────────────────────────────────────────────────────────

TEST_F(PhShaderLightRender, TellsWhatTheLightIs) {
  scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  Drawing drawing;
  auto *light = drawing.add<PhShaderLightNode>();
  // The sun looks at the origin from (4, 3, -1), the camera at the middle.
  const PhVector3f to = PhVector3f(4.0f, 3.0f, -1.0f).normalized();
  const PhVector3f eye = PhVector3f(0.5f, 2.7f, -4.0f).normalized();
  EXPECT_NEAR(of(drawing, light, "facing").x(), to.y(), 0.01f);
  EXPECT_NEAR(of(drawing, light, "direction").x(), to.x(), 0.01f);
  EXPECT_NEAR(of(drawing, light, "shadow").x(), 1.0f, 0.01f);
  EXPECT_NEAR(of(drawing, light, "highlight").x(), (to + eye).normalized().y(),
              0.01f);
  auto *up = drawing.add<PhShaderVector3Node>();
  up->setValue(to);
  drawing.wire(up, "out", light, "normal");
  EXPECT_NEAR(of(drawing, light, "facing").x(), 1.0f, 0.01f);

  // Under something it is in its shadow, and as bright.
  const float bright = of(drawing, light, "color").x();
  EXPECT_GT(bright, 0.1f);
  auto *roof = show(
      resource(PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 0.1f, 1.0f)), plain());
  roof->transform().setPosition(PhVector3f(0.0f, 0.3f, 0.0f) + to * 1.5f);
  EXPECT_NEAR(of(drawing, light, "shadow").x(), 0.0f, 0.01f);
  EXPECT_NEAR(of(drawing, light, "color").x(), bright, 0.01f);
}

TEST_F(PhShaderLightRender, IsMattByItself) {
  auto *ball = show(
      resource(PhPrimitiveMesh3d::makeSphereGeometry(0.6f, 64, 48)), material);
  ball->transform().setPosition({0.2f, 1.0f, 0.0f});
  lamp({-3.0f, 2.0f, -2.0f}, PhColor(0.3f, 0.5f, 1.0f, 1.0f));
  Drawing drawing;
  auto *surface = custom(drawing);
  compile(drawing);
  const PhImage matt = picture();

  // The same said in nodes.
  auto *light = drawing.add<PhShaderLightNode>();
  auto *facing = drawing.add<PhShaderMathNode>();
  facing->setOperation(PhShaderMathNode::Operation::Max);
  facing->setB(0.0f);
  drawing.wire(light, "facing", facing, "a");
  auto *color = drawing.add<PhShaderColorNode>();
  color->setValue(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  auto *there = times(drawing, facing, "out", light, "shadow");
  auto *shone = times(drawing, there, "out", light, "color");
  drawing.wire(times(drawing, shone, "out", color, "color"), "out", surface,
               "lighting");
  compile(drawing);
  EXPECT_EQ(between(matt, picture(), 1).far, 0);
}

// As the scene lights what mirrors nothing, by every kind of light.
TEST_F(PhShaderLightRender, IsLitAsTheOthersAre) {
  using Type = PhLightComponent3d::LightType;
  auto *ball = show(
      resource(PhPrimitiveMesh3d::makeSphereGeometry(0.6f, 64, 48)), material);
  ball->transform().setPosition({0.2f, 1.0f, 0.0f});
  auto *sun = scene.rootNode()->findChild("Sun");
  ASSERT_TRUE(sun);
  sun->setActive(false);
  Drawing drawing;
  custom(drawing);
  Drawing pbr;
  auto *other = pbr.add<PhShaderSurfaceNode>();
  other->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  other->setSpecularWeight(0.0f);
  other->setRoughness(1.0f);
  compile(drawing);
  const PhImage dark = picture();
  for (const Type type : {Type::Directional, Type::Point, Type::Spot,
                          Type::Rectangle, Type::Disk}) {
    SCOPED_TRACE(int(type));
    auto *node =
        lamp({-1.5f, 2.2f, -1.2f}, PhColor(0.9f, 0.8f, 0.6f, 1.0f), type);
    compile(drawing);
    const PhImage matt = picture();
    EXPECT_GT(between(dark, matt).far, 2000);
    compile(pbr);
    const auto off = between(matt, picture(), 6);
    EXPECT_LT(off.mean, 1.0f);
    EXPECT_LT(off.far, kSize * kSize / 250);
    node->setActive(false);
  }
}

// A sheet seen from behind is lit by what falls on that side, whether the graph
// says nothing of its normal, says the surface's, or has turned it over.
TEST_F(PhShaderLightRender, LightsTheSideThatIsSeen) {
  // It has on what is tried here.
  floor->setActive(false);
  enum class Normal { Unwired, Geometry, Side };
  const auto sheet = resource(PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f));
  const auto seen = [&](std::shared_ptr<PhMaterial3dResource> look, bool behind,
                        float mirrored) {
    auto *node = show(sheet, std::move(look));
    node->transform().setPosition({0.0f, 0.6f, 0.0f});
    node->setEulerAngles({0.0f, 0.0f, behind ? 180.0f : 0.0f});
    node->transform().setScale({mirrored, 1.0f, 1.0f});
    PhImage drawn = picture();
    node->setActive(false);
    return drawn;
  };
  const PhImage empty = picture();
  const PhImage standard = seen(plain(), false, 1.0f);
  EXPECT_GT(between(empty, standard).far, 2000);
  for (const Shading shading : {Shading::Pbr, Shading::Custom})
    for (const bool byNodes : {false, true})
      for (const Normal normal :
           {Normal::Unwired, Normal::Geometry, Normal::Side}) {
        // Nothing to wire it into.
        if (byNodes && shading == Shading::Pbr)
          continue;
        SCOPED_TRACE(::testing::Message()
                     << "shading " << int(shading) << ", by nodes " << byNodes
                     << ", normal " << int(normal));
        Drawing drawing;
        PhShaderSurfaceNode *surface = nullptr;
        if (shading == Shading::Custom) {
          surface = custom(drawing);
        } else {
          surface = drawing.add<PhShaderSurfaceNode>();
          surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
          surface->setRoughness(0.5f);
        }
        PhGraphNode *given = nullptr;
        if (normal == Normal::Geometry)
          given = drawing.add<PhShaderGeometryNode>();
        else if (normal == Normal::Side)
          given = drawing.add<PhShaderSideNode>();
        if (byNodes) {
          surface->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
          auto *light = drawing.add<PhShaderLightNode>();
          auto *around = drawing.add<PhShaderAmbientLightNode>();
          if (given) {
            drawing.wire(given, "normal", light, "normal");
            drawing.wire(given, "normal", around, "normal");
          }
          auto *facing = times(drawing, light, "facing", light, "color");
          drawing.wire(facing, "out", surface, "lighting");
          drawing.wire(around, "light", surface, "emission");
        } else if (given) {
          drawing.wire(given, "normal", surface, "normal");
        }
        compile(drawing);
        const PhImage front = seen(material, false, 1.0f);
        // White by its nodes, it is much like the ground behind it.
        EXPECT_GT(between(empty, front).far, 1000);
        if (shading == Shading::Pbr)
          EXPECT_LT(between(standard, front).mean, 1.0f);
        for (const float mirrored : {1.0f, -1.0f})
          for (const bool behind : {false, true})
            EXPECT_LT(between(front, seen(material, behind, mirrored), 3).far,
                      kSize * kSize / 250)
                << "behind " << behind << ", mirrored " << mirrored;
      }
}

// By its texture coordinates, whichever way round they and it lie.
TEST_F(PhShaderLightRender, LaidOutItIsLitFromOutside) {
  floor->setActive(false);
  auto camera = std::make_shared<PhUvCameraComponent3d>();
  auto *eye = add("Flat");
  eye->transform().setPosition({0.5f, 3.0f, -4.0f});
  eye->addComponent(camera);
  lamp({-0.6f, 1.6f, 0.4f}, PhColor(0.9f, 0.8f, 0.6f, 1.0f));
  const auto sheet = resource(PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f));
  const auto laidOut = [&](std::shared_ptr<PhMaterial3dResource> look,
                           float mirrored) {
    auto *node = show(sheet, std::move(look));
    node->transform().setPosition({0.0f, 0.6f, 0.0f});
    node->transform().setScale({1.0f, 1.0f, mirrored});
    camera->setSubject(PhRef<PhNode3d>(node));
    PhScene3dRenderer view;
    view.setSize(kSize, kSize);
    view.postProcess().setToneMapping(PhToneMapping::None);
    PhImage image(kSize, kSize, PhPixelFormat::RGBA8);
    const bool drawn = view.render(scene, *camera) && view.image();
    EXPECT_TRUE(drawn);
    if (drawn)
      std::memcpy(image.data(), view.image()->data(),
                  size_t(kSize) * kSize * 4);
    node->setActive(false);
    return image;
  };
  auto *sun = scene.rootNode()->findChild("Sun");
  ASSERT_TRUE(sun);
  for (const Shading shading : {Shading::Pbr, Shading::Custom}) {
    SCOPED_TRACE(int(shading));
    Drawing drawing;
    if (shading == Shading::Custom) {
      custom(drawing);
    } else {
      auto *surface = drawing.add<PhShaderSurfaceNode>();
      surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
      surface->setRoughness(0.5f);
    }
    compile(drawing);
    for (const float mirrored : {1.0f, -1.0f}) {
      SCOPED_TRACE(mirrored);
      const PhImage lit = laidOut(material, mirrored);
      sun->setActive(false);
      EXPECT_GT(between(lit, laidOut(material, mirrored)).far,
                kSize * kSize / 2);
      sun->setActive(true);
      if (shading == Shading::Pbr) {
        const auto off = between(laidOut(plain(), mirrored), lit);
        EXPECT_LT(off.mean, 1.0f);
        EXPECT_LT(off.far, kSize * kSize / 250);
      }
    }
  }
}

TEST_F(PhShaderLightRender, LightsAddUp) {
  scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto *sun = scene.rootNode()->findChild("Sun");
  ASSERT_TRUE(sun);
  auto *blue = lamp({-3.0f, 2.0f, -2.0f}, PhColor(0.1f, 0.2f, 0.8f, 1.0f));
  Drawing drawing;
  auto *light = drawing.add<PhShaderLightNode>();
  // Each cut to a step of its own, which the sum of them would not come to.
  auto *step = drawing.add<PhShaderCompareNode>();
  step->setComparison(PhShaderCompareNode::Comparison::Greater);
  step->setB(0.2f);
  drawing.wire(light, "facing", step, "a");
  auto *cartoon = times(drawing, step, "out", light, "color");
  const PhVector3f both = of(drawing, cartoon, "out");
  sun->setActive(false);
  const PhVector3f one = middle();
  sun->setActive(true);
  blue->setActive(false);
  const PhVector3f other = middle();
  EXPECT_GT(one.z(), 0.02f);
  EXPECT_GT(other.x(), 0.02f);
  EXPECT_NEAR((both - one - other).norm(), 0.0f, 0.02f);
}

TEST_F(PhShaderLightRender, TheLightAllRoundIsWhatTheBaseColourHas) {
  scene.setAmbientLight(PhColor(0.5f, 0.3f, 0.2f, 1.0f));
  Drawing drawing;
  auto *surface = custom(drawing);
  surface->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  auto *none = drawing.add<PhShaderFloatNode>();
  none->setValue(0.0f);
  drawing.wire(none, "out", surface, "lighting");
  compile(drawing);
  const PhVector3f own = middle();
  EXPECT_GT(own.x(), 0.05f);
  surface->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto *around = drawing.add<PhShaderAmbientLightNode>();
  drawing.wire(around, "light", surface, "emission");
  compile(drawing);
  EXPECT_NEAR((middle() - own).norm(), 0.0f, 0.01f);
}

// Bright above and dark below: a floor mirrors what is above it, and is told
// what is wherever else it asks.
TEST_F(PhShaderLightRender, WhatIsAllRoundIsSeenAlongAnyWay) {
  auto image = std::make_shared<PhImage>(64, 32, PhPixelFormat::RGBA8);
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 64; ++x)
      image->setPixel(x, y,
                      y < 16 ? PhColor(0.9f, 0.6f, 0.3f, 1.0f)
                             : PhColor(0.0f, 0.0f, 0.3f, 1.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  texture->prepareGpuResources();
  auto around = std::make_shared<PhEnvironmentComponent3d>();
  around->setToneMapping(PhToneMapping::None);
  around->setTexture(PhRef<PhTextureResource>(texture));
  add("Environment")->addComponent(around);

  Drawing drawing;
  auto *surface = custom(drawing);
  surface->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto *ambient = drawing.add<PhShaderAmbientLightNode>();
  drawing.wire(ambient, "mirrored", surface, "emission");
  compile(drawing);
  const PhVector3f mirrored = middle();
  EXPECT_GT(mirrored.x(), 0.3f);
  auto *way = drawing.add<PhShaderVector3Node>();
  drawing.wire(way, "out", ambient, "direction");
  // How long it is does not matter.
  way->setValue(PhVector3f(0.0f, 5.0f, 0.0f));
  compile(drawing);
  EXPECT_NEAR((middle() - mirrored).norm(), 0.0f, 0.02f);
  way->setValue(PhVector3f(0.0f, -5.0f, 0.0f));
  compile(drawing);
  const PhVector3f below = middle();
  EXPECT_LT(below.x(), 0.02f);
  EXPECT_GT(below.z(), 0.02f);
}

// Kept under its own name: what is read back is lit as it was.
TEST_F(PhShaderLightRender, IsCustomWithoutTheCompilerToo) {
  Drawing drawing;
  auto *surface = custom(drawing);
  auto *light = drawing.add<PhShaderLightNode>();
  drawing.wire(times(drawing, light, "facing", light, "color"), "out", surface,
               "lighting");
  compile(drawing);
  const PhImage made = picture();
  const std::string file = PhFilePath::toUtf8(project.path / "Lit.shadergraph");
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
  EXPECT_EQ(shipped->program()->shading, PhShaderGraphProgram::Shading::Custom);
  material->setGraph(PhRef<PhShaderGraphResource>(shipped));
  EXPECT_EQ(between(made, picture(), 0).far, 0);
}

// ── Decals ───────────────────────────────────────────────────────────────────

// One makes the surface of a graph another as it does the engine's own, and is
// not a light to a graph that asks for each.
TEST_F(PhShaderLightRender, ADecalLiesOnTheSurfaceOfAGraph) {
  lamp({1.0f, 5.0f, 0.0f}, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const PhColor own(0.7f, 0.4f, 0.2f, 1.0f), blue(0.1f, 0.2f, 0.9f, 1.0f);
  const auto shows = [&](const PhColor &color) {
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setShading(Shading::Pbr);
    surface->setBaseColor(color);
    compile(drawing);
    return middle();
  };
  const auto lights = [&] {
    Drawing drawing;
    return of(drawing, drawing.add<PhShaderLightNode>(), "color");
  };
  const PhVector3f bare = shows(own), want = shows(blue), light = lights();
  EXPECT_GT((bare - want).norm(), 0.05f);

  auto *node = add("Decal");
  node->transform().setPosition({0.0f, 0.5f, 0.0f});
  node->transform().lookAt(PhVector3f(0.0f, 0.3f, 0.0001f));
  auto decal = std::make_shared<PhDecalComponent3d>();
  decal->setSize({2.0f, 2.0f, 1.0f});
  decal->setBaseColor(blue);
  decal->setSurfaceWeight(0.0f);
  node->addComponent(decal);
  EXPECT_LT((shows(own) - want).norm(), 0.015f);
  EXPECT_LT((lights() - light).norm(), 0.015f);
}
