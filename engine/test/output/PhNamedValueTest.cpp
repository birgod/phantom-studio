#include "output/PhNamedValue.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "os/PhFilePath.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/control/PhVariablesResource.hpp"
#include "resource/graph/PhGeometryGraphResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhGeometryGraphComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhTextComponent3d.hpp"
#include "PhProject.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {
namespace fs = std::filesystem;

class PhNamedValueTest : public ::testing::Test {
protected:
  static fs::path _root;
  PhScene3d scene;
  PhNode3d *left = nullptr;
  PhNode3d *lamp = nullptr;
  std::shared_ptr<PhLightComponent3d> light;
  std::shared_ptr<PhTextComponent3d> text;
  PhNamedValues values;

  static void SetUpTestSuite() {
    _root = fs::temp_directory_path() /
            ("ph_named_value_test_" + std::to_string(std::random_device{}()));
    fs::create_directories(_root / "user");
    PhFilePath::setUserRoot(_root / "user");
    auto &engine = PhEngine::instance();
    ASSERT_TRUE(engine.initialize());
    const std::string project = PhFilePath::toUtf8(_root / "project");
    ASSERT_TRUE(PhProject::create(project, "Show"));
    ASSERT_NE(engine.openProject(project), nullptr);
    auto &assets = engine.getSubsystem<PhAssetServer>();
    fs::create_directories(PhFilePath::assetsRoot() / "Cold");
    fs::create_directories(PhFilePath::assetsRoot() / "Warm");
    const auto make = [&](const char *type, const char *name) {
      ASSERT_TRUE(assets.createAsset(
          type, PhFilePath::toUtf8(PhFilePath::assetsRoot() / name)));
    };
    make("PbrMaterial3dResource", "Warm/Red.asset");
    make("PbrMaterial3dResource", "Warm/Paint.asset");
    make("PbrMaterial3dResource", "Cold/Paint.asset");
    make("VariablesResource", "Show.asset");
    make("SphereMesh3dResource", "Ball.asset");
  }
  static void TearDownTestSuite() {
    PhEngine::instance().finalize();
    std::error_code error;
    fs::remove_all(_root, error);
  }

  void SetUp() override {
    left = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Left"));
    lamp = left->addChild(std::make_unique<PhNode3d>("Front Lamp"));
    light = std::make_shared<PhLightComponent3d>();
    lamp->addComponent(light);
    auto *sign = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Sign"));
    text = std::make_shared<PhTextComponent3d>();
    sign->addComponent(text);
  }

  template <typename T> static std::shared_ptr<T> open(const char *name) {
    const auto id =
        PhEngine::instance()
            .getSubsystem<PhAssetServer>()
            .assetByPath(PhFilePath::toUtf8(PhFilePath::assetsRoot() / name))
            .id;
    const auto held = PhAssetServer::resolveReference(id, nullptr).objectRef();
    return std::shared_ptr<T>(
        held, dynamic_cast<T *>(static_cast<PhObject *>(held.get())));
  }

  // Why not; the two ways of asking agree.
  std::string set(const std::string &line) {
    const auto value = PhNamedValue::from(line);
    EXPECT_TRUE(value.has_value()) << line;
    const std::string before = PhNamedValues::whyNot({&scene}, *value);
    const std::string why = values.set({&scene}, *value);
    EXPECT_EQ(before, why);
    return why;
  }
};
fs::path PhNamedValueTest::_root;
} // namespace

TEST_F(PhNamedValueTest, IsReadAtTheFirstEqualsSign) {
  const auto value = PhNamedValue::from(" Lamp.intensity = a=b ");
  ASSERT_TRUE(value);
  EXPECT_EQ(value->name, "Lamp.intensity");
  EXPECT_EQ(value->value, "a=b");
  EXPECT_EQ(PhNamedValue::from(R"("a=b".c=)"),
            (PhNamedValue{R"("a=b".c)", ""}));
  EXPECT_FALSE(PhNamedValue::from("Lamp.intensity"));
  EXPECT_FALSE(PhNamedValue::from("= 3"));
}

TEST_F(PhNamedValueTest, SetsWhatAnObjectAndItsComponentsHave) {
  EXPECT_EQ(set("Front Lamp.intensity = 7.5"), "");
  EXPECT_EQ(light->intensity(), 7.5f);
  // As an expression has it, and a reference that was copied.
  EXPECT_EQ(set(R"(@"Front Lamp".intensity = 3)"), "");
  EXPECT_EQ(light->intensity(), 3.0f);
  EXPECT_EQ(set("Left/Front Lamp.intensity = 4"), "");
  EXPECT_EQ(light->intensity(), 4.0f);
  EXPECT_EQ(set("Front Lamp#LightComponent3d.intensity = 5"), "");
  EXPECT_EQ(light->intensity(), 5.0f);
  EXPECT_EQ(set("Front Lamp.castShadows = true"), "");
  EXPECT_TRUE(light->castShadows());
  EXPECT_EQ(set("Front Lamp.color = [0, 0.5, 1]"), "");
  EXPECT_EQ(light->color().g, 0.5f);
  EXPECT_EQ(light->color().a, 1.0f);
  EXPECT_EQ(set("Front Lamp.color = #ff0000"), "");
  EXPECT_EQ(light->color().r, 1.0f);
  EXPECT_EQ(light->color().g, 0.0f);
  EXPECT_EQ(set("Front Lamp.lightType = Spot"), "");
  EXPECT_EQ(light->lightType(), PhLightComponent3d::LightType::Spot);
  EXPECT_EQ(set("Left.position = [1, 2, 3]"), "");
  EXPECT_EQ(left->transform().position(), PhVector3f(1, 2, 3));
  EXPECT_EQ(set("Left.position.y = -5"), "");
  EXPECT_EQ(left->transform().position(), PhVector3f(1, -5, 3));
}

TEST_F(PhNamedValueTest, TextIsTextWhateverItLooksLike) {
  EXPECT_EQ(set("Sign.text = 12"), "");
  EXPECT_EQ(text->text(), "12");
  EXPECT_EQ(set(R"(Sign.text = "Hello, you")"), "");
  EXPECT_EQ(text->text(), "Hello, you");
  EXPECT_EQ(set("Sign.text = 開演です"), "");
  EXPECT_EQ(text->text(), "開演です");
}

TEST_F(PhNamedValueTest, ReachesAssetsByNameAndPath) {
  const auto red = open<PhPbrMaterial3dResource>("Warm/Red.asset");
  ASSERT_NE(red, nullptr);
  EXPECT_EQ(set("Red.baseColor = [0.25, 0, 0]"), "");
  EXPECT_EQ(red->baseColor().r, 0.25f);
  EXPECT_EQ(set("Warm/Red.baseColor = [0.5, 0, 0]"), "");
  EXPECT_EQ(red->baseColor().r, 0.5f);
  EXPECT_EQ(set("Warm/Red.asset.baseColor.g = 1"), "");
  EXPECT_EQ(red->baseColor().g, 1.0f);
  EXPECT_NE(set("Paint.baseColor = [1, 0, 0]").find("2 assets"),
            std::string::npos);
  EXPECT_EQ(set("Cold/Paint.baseColor = [1, 0, 0]"), "");

  // And what shows one is given another by the same names.
  auto *ball = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Ball"));
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  ball->addComponent(renderer);
  EXPECT_EQ(set("Ball.materials = Red"), "");
  ASSERT_EQ(renderer->materials().size(), 1u);
  EXPECT_EQ(renderer->materials()[0].get(), red.get());
  EXPECT_EQ(set(R"(Ball.materials = ["Cold/Paint", "Warm/Paint"])"), "");
  ASSERT_EQ(renderer->materials().size(), 2u);
  EXPECT_EQ(set("Ball.materials[1] = Warm/Red"), "");
  ASSERT_EQ(renderer->materials().size(), 2u);
  EXPECT_EQ(renderer->materials()[1].get(), red.get());
  EXPECT_NE(renderer->materials()[0].get(), red.get());
  EXPECT_NE(set("Ball.materials[2] = Red").find("2 entries"),
            std::string::npos);
  EXPECT_NE(set("Ball.materials = Nobody").find("no asset called Nobody"),
            std::string::npos);
  EXPECT_NE(set("Ball.materials = Show"), ""); // no material
  auto mesh = std::make_shared<PhMeshComponent3d>();
  ball->addComponent(mesh);
  EXPECT_EQ(set("Ball.mesh = Ball"), "");
  EXPECT_TRUE(mesh->mesh().isValid());
  EXPECT_EQ(set("Ball.mesh ="), "");
  EXPECT_FALSE(mesh->mesh().isValid());
}

TEST_F(PhNamedValueTest, AnEntryIsOneTheGraphHas) {
  PhGraph graph;
  graph.setFamily(PhGeometryGraphResource::kFamily);
  auto input = std::make_shared<PhGraphInputNode>();
  input->setParameters({"height (number 0..10) = 2", "tint (color)"});
  graph.addNode(input);
  auto tree = std::make_shared<PhGeometryGraphResource>();
  tree->setModel(PhGraphArchive::saveGraph(graph));
  auto component = std::make_shared<PhGeometryGraphComponent3d>();
  scene.rootNode()
      ->addChild(std::make_unique<PhNode3d>("Tree"))
      ->addComponent(component);
  component->setGraph(PhRef<PhGeometryGraphResource>(tree));
  EXPECT_EQ(set("Tree.values[height] = 5"), "");
  const auto entry = [&](const char *name) {
    const auto members =
        component->values().getAs<std::map<std::string, PhVariant>>();
    return members && members->contains(name) ? members->at(name) : PhVariant();
  };
  EXPECT_EQ(entry("height").toDouble(), 5.0);
  EXPECT_EQ(set("Tree.values[tint] = #ff0000"), "");
  EXPECT_EQ(entry("height").toDouble(), 5.0);
  EXPECT_TRUE(entry("tint").isValid());
  EXPECT_NE(set("Tree.values[width] = 5").find("there is height, tint"),
            std::string::npos);
}

TEST_F(PhNamedValueTest, AVariableStartsWithIt) {
  const auto show = open<PhVariablesResource>("Show.asset");
  ASSERT_NE(show, nullptr);
  show->setVariables({"brightness (number 0..1) = 0.5", "tint (color)"});
  EXPECT_EQ(set("Show.brightness = 0.25"), "");
  EXPECT_EQ(show->value("brightness").toDouble(), 0.25);
  show->reset();
  EXPECT_EQ(show->value("brightness").toDouble(), 0.25);
  EXPECT_EQ(set("Show.tint = [1, 0, 0.5]"), "");
  EXPECT_NE(set("Show.brightness = loud"), "");
  EXPECT_NE(set("Show.volume = 1").find("no variable volume"),
            std::string::npos);
}

TEST_F(PhNamedValueTest, SaysWhyNot) {
  EXPECT_NE(set("Nobody.intensity = 1").find("Nobody"), std::string::npos);
  EXPECT_NE(set("Front Lamp.colour = 1").find("no property colour"),
            std::string::npos);
  light->setIntensity(2.0f);
  EXPECT_NE(set("Front Lamp.intensity = bright").find("is no number"),
            std::string::npos);
  EXPECT_NE(set("Front Lamp.intensity = [1, 2]"), "");
  EXPECT_NE(set("Front Lamp.castShadows = 3"), "");
  EXPECT_NE(set("Front Lamp.lightType = Candle").find("no choice Candle"),
            std::string::npos);
  EXPECT_NE(set("Left.position = [1, 2]").find("3 numbers"), std::string::npos);
  EXPECT_NE(set("Left.position = up"), "");
  EXPECT_NE(set("intensity = 1"), "");
  EXPECT_EQ(light->intensity(), 2.0f);

  PhObjectExpressions::set(*light, "intensity", "time * 2");
  EXPECT_NE(set("Front Lamp.intensity = 1").find("expression"),
            std::string::npos);
  PhObjectExpressions::set(*light, "intensity", "");

  // One of two, by what it is in.
  auto *right = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Right"));
  right->addChild(std::make_unique<PhNode3d>("Front Lamp"))
      ->addComponent(std::make_shared<PhLightComponent3d>());
  EXPECT_NE(set("Front Lamp.intensity = 9").find("2 objects"),
            std::string::npos);
  EXPECT_EQ(set("Left/Front Lamp.intensity = 9"), "");
  EXPECT_EQ(light->intensity(), 9.0f);
}
