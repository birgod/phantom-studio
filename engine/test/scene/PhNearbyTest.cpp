#include <PhEngine.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <reflection/PhMethodInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhNearbyComponent3d.hpp>
#include <scene/3d/components/PhSolidComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// The things near a place (PhScene3d::nodesNear), and the component that keeps
// looking for them.
namespace {

using Names = std::vector<std::string>;

class PhNearby : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.display = PhEngineDisplay::Off;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  template <typename T> static T &give(PhNode3d *node) {
    auto component = std::make_shared<T>();
    T &raw = *component;
    node->addComponent(std::move(component));
    return raw;
  }
  PhNode3d *at(const char *name, float x, PhNode3d *under = nullptr) {
    PhNode3d *node = (under ? under : scene.rootNode())->createChild(name);
    node->transform().setPosition(PhVector3f(x, 0.0f, 0.0f));
    return node;
  }
  // A metre to each side.
  PhNode3d *cube(const char *name, float x, PhNode3d *under = nullptr) {
    PhNode3d *node = at(name, x, under);
    give<PhMeshComponent3d>(node).setMesh(mesh);
    return node;
  }
  static Names namesOf(const std::vector<PhNode3d *> &nodes) {
    Names names;
    for (const PhNode3d *each : nodes)
      names.push_back(each->name());
    return names;
  }
  Names near(float x, float distance, const char *tag = "",
             const PhNode3d *except = nullptr) {
    const PhVector3f place(x, 0.0f, 0.0f);
    const auto nodes = scene.nodesNear(place, distance, tag, except);
    // The nearest is the first of all.
    const auto all = scene.nodesNear(place, 1e6f, tag, except);
    EXPECT_EQ(scene.nearestNode(place, 0.0f, tag, except),
              all.empty() ? nullptr : all.front());
    EXPECT_EQ(scene.nearestNode(place, distance, tag, except),
              nodes.empty() ? nullptr : nodes.front());
    return namesOf(nodes);
  }

  std::shared_ptr<PhMesh3dResource> mesh = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(2.0f, 2.0f, 2.0f));
  PhScene3d scene;
};

} // namespace

TEST_F(PhNearby, NearestFirstByWhatIsOnThem) {
  EXPECT_EQ(near(0.0f, 100.0f), Names());
  cube("Far", 10.0f);
  cube("Close", -4.0f);
  give<PhLightComponent3d>(at("Lamp", 5.0f));
  at("Mark", 0.5f);
  // The box begins at 3, the lamp and the mark have none.
  EXPECT_EQ(near(0.0f, 100.0f), (Names{"Mark", "Close", "Lamp", "Far"}));
  EXPECT_EQ(near(0.0f, 3.0f), (Names{"Mark", "Close"}));
  EXPECT_EQ(near(0.0f, 2.9f), (Names{"Mark"}));
  EXPECT_EQ(near(10.5f, 0.0f), (Names{"Far"})) << "within its box";
  const auto found = scene.nearby(PhVector3f(0.0f, 0.0f, 0.0f), 3.0f);
  ASSERT_EQ(found.size(), 2u);
  EXPECT_FLOAT_EQ(found[0].distance, 0.5f);
  EXPECT_FLOAT_EQ(found[1].distance, 3.0f);
  EXPECT_TRUE(scene.nodesNear(PhVector3f(0.0f, 0.0f, 0.0f), -1.0f).empty());
  EXPECT_TRUE(scene.nodesNear(PhVector3f(NAN, 0.0f, 0.0f), 100.0f).empty());
}

TEST_F(PhNearby, AGroupIsWhereItsThingsAre) {
  PhNode3d *rocks = at("Rocks", 0.0f);
  PhNode3d *rock = cube("Rock", 20.0f, rocks);
  cube("Pebble", 30.0f, rocks);
  EXPECT_EQ(near(0.0f, 5.0f), Names());
  EXPECT_EQ(near(0.0f, 50.0f), (Names{"Rock", "Pebble"}));

  // What has the tag is found once, for all of it.
  rocks->setTag("obstacle");
  EXPECT_EQ(near(0.0f, 5.0f, "obstacle"), Names());
  EXPECT_EQ(near(0.0f, 50.0f, "obstacle"), (Names{"Rocks"}));
  EXPECT_FLOAT_EQ(
      scene.nearby(PhVector3f(35.0f, 0.0f, 0.0f), 50.0f, "obstacle")[0]
          .distance,
      4.0f);
  // One within another is that one.
  rock->setTag("obstacle");
  EXPECT_EQ(near(0.0f, 50.0f, "obstacle"), (Names{"Rock", "Rocks"}));
  EXPECT_EQ(near(0.0f, 50.0f, "nobody"), Names());
}

TEST_F(PhNearby, WhoLooksAboutDoesNotFindItself) {
  PhNode3d *robot = at("Robot", 0.0f);
  PhNode3d *body = cube("Body", 0.0f, robot);
  PhNode3d *eye = cube("Eye", 0.0f, body);
  cube("Lens", 0.5f, eye);
  cube("Arm", 2.0f, robot);
  cube("Wall", 5.0f);
  robot->setTag("robot");
  EXPECT_EQ(near(0.0f, 10.0f, "", eye), (Names{"Arm", "Wall"}))
      << "nor what it is on, or what is on it";
  EXPECT_EQ(near(0.0f, 10.0f, "", robot), (Names{"Wall"}));
  EXPECT_EQ(near(0.0f, 10.0f, "robot", eye), Names());
  EXPECT_EQ(near(0.0f, 10.0f, "robot"), (Names{"Robot"}));
}

TEST_F(PhNearby, OnlyWhatIsActiveAndOfTheScene) {
  PhNode3d *off = cube("Off", 1.0f);
  at("Editors", 1.0f)->setFlag(PhNodeFlag::EditorOnly, true);
  cube("Part", 2.0f, cube("Model", 4.0f))->setFlag(PhNodeFlag::OfPrefab, true);
  EXPECT_EQ(near(0.0f, 100.0f), (Names{"Off", "Model"}))
      << "a part is what it is a part of";
  off->setActive(false);
  EXPECT_EQ(near(0.0f, 100.0f), (Names{"Model"}));
  off->setActive(true);
  EXPECT_EQ(near(0.0f, 100.0f), (Names{"Off", "Model"}));
}

// A solid says itself how large it is, as it is asked.
TEST_F(PhNearby, WhatIsNoMeshSaysHowLargeItIs) {
  PhNode3d *node = at("Blob", 10.0f);
  auto &solid = give<PhSolidComponent3d>(node);
  ASSERT_TRUE(solid.extent().has_value());
  const PhAABB box = *solid.extent();
  ASSERT_TRUE(box.isValid());
  ASSERT_LT(box.min.x(), 10.0f);
  const auto distance = [&] {
    const auto found = scene.nearby(PhVector3f(0.0f, 0.0f, 0.0f), 100.0f);
    return found.empty() ? -1.0f : found[0].distance;
  };
  EXPECT_FLOAT_EQ(distance(), box.min.x());
  node->transform().setPosition(PhVector3f(12.0f, 0.0f, 0.0f));
  EXPECT_FLOAT_EQ(distance(), box.min.x() + 2.0f);
}

// The tree is brought up to what moves; so it finds what one made anew does.
TEST_F(PhNearby, FollowsWhateverIsDone) {
  std::mt19937 numbers(3);
  const auto random = [&](float low, float high) {
    return std::uniform_real_distribution<float>(low, high)(numbers);
  };
  std::vector<PhNode3d *> nodes{scene.rootNode()};
  for (int i = 0; i < 300; ++i) {
    PhNode3d *under = nodes[size_t(random(0.0f, float(nodes.size()) - 0.5f))];
    const std::string name = "N" + std::to_string(i);
    nodes.push_back(i % 3 ? cube(name.c_str(), random(-20.0f, 20.0f), under)
                          : at(name.c_str(), random(-20.0f, 20.0f), under));
  }
  const auto distanceOf = [&](PhNode3d *node, const PhVector3f &from) {
    const auto *shape = node->getComponent<PhMeshComponent3d>();
    PhAABB box;
    if (shape && shape->isEnabled())
      box = mesh->localBounds().transformed(node->worldMatrix());
    else {
      bool isAnyUnder = false;
      const auto walk = [&](const auto &self, PhNode3d *each) -> void {
        for (size_t i = 0; i < each->childCount(); ++i) {
          PhNode3d *child = each->getChild(i);
          const auto *on = child->getComponent<PhMeshComponent3d>();
          isAnyUnder = isAnyUnder || (child->isActive() && on);
          if (child->isActive())
            self(self, child);
        }
      };
      walk(walk, node);
      if (isAnyUnder)
        return std::numeric_limits<float>::infinity();
      const PhMatrix4f world = node->worldMatrix();
      box.expand(PhVector3f(world(0, 3), world(1, 3), world(2, 3)));
    }
    PhVector3f off;
    for (int axis = 0; axis < 3; ++axis)
      off[axis] = std::max(
          {0.0f, box.min[axis] - from[axis], from[axis] - box.max[axis]});
    return off.norm();
  };
  for (int round = 0; round < 60; ++round) {
    for (int i = 0; i < (round % 10 == 9 ? 200 : 3); ++i) {
      PhNode3d *node = nodes[size_t(random(1.0f, float(nodes.size()) - 0.5f))];
      node->transform().setPosition(
          PhVector3f(random(-20.0f, 20.0f), random(-2.0f, 2.0f), 0.0f));
    }
    if (round % 7 == 6)
      nodes[size_t(random(1.0f, float(nodes.size()) - 0.5f))]->setActive(
          round % 2 == 0);
    if (round % 13 == 12)
      nodes.push_back(cube("New", random(-20.0f, 20.0f)));
    const PhVector3f from(random(-60.0f, 60.0f), 0.0f, random(-5.0f, 5.0f));
    std::vector<PhNode3d *> expected;
    float nearest = std::numeric_limits<float>::infinity();
    for (PhNode3d *node : nodes)
      if (node != scene.rootNode() && node->isActiveInHierarchy()) {
        const float distance = distanceOf(node, from);
        nearest = std::min(nearest, distance);
        if (distance <= 15.0f)
          expected.push_back(node);
      }
    auto found = scene.nodesNear(from, 15.0f);
    std::ranges::sort(expected);
    std::ranges::sort(found);
    EXPECT_EQ(found, expected) << round;
    PhNode3d *first = scene.nearestNode(from);
    ASSERT_NE(first, nullptr);
    EXPECT_FLOAT_EQ(distanceOf(first, from), nearest) << round;
  }
}

TEST_F(PhNearby, AScriptMayAsk) {
  cube("One", 3.0f);
  cube("Two", 9.0f)->setTag("goal");
  PhTypeInfo *type = scene.typeInfo();
  ASSERT_NE(type, nullptr);
  const auto call = [&](const char *name, std::vector<PhVariant> arguments) {
    void *self = dynamic_cast<void *>(&scene);
    PhMethodInfo *method = type->resolveMethod(name, self, &self);
    EXPECT_NE(method, nullptr) << name;
    for (size_t i = arguments.size(); i < method->parameterCount(); ++i) {
      EXPECT_TRUE(method->parameters()[i].hasDefaultValue()) << name << i;
      arguments.push_back(method->parameters()[i].defaultValue());
    }
    const PhInvokeResult result = method->tryCall(self, arguments);
    EXPECT_TRUE(result.success) << result.diagnostic;
    return result.value;
  };
  const PhVariant from(std::make_shared<PhVector3f>(0.0f, 0.0f, 0.0f));
  const auto nameOf = [](const PhVariant &node) {
    return static_cast<PhNode3d *>(node.rawPtr())->name();
  };
  EXPECT_EQ(nameOf(call("nearestNode", {from})), "One");
  EXPECT_EQ(nameOf(call("nearestNode", {from, PhVariant(0.0f),
                                        PhVariant(std::string("goal"))})),
            "Two");
  EXPECT_TRUE(call("nodesNear", {from, PhVariant(5.0f)}).isValid());
}

TEST_F(PhNearby, TheComponentTellsWhoComesAndGoes) {
  PhNode3d *guard = cube("Guard", 0.0f);
  auto &sees = give<PhNearbyComponent3d>(guard);
  sees.setRadius(5.0f);
  sees.setTag("guest");
  PhNode3d *first = cube("First", 4.0f), *second = cube("Second", 20.0f);
  cube("Table", 1.0f);
  first->setTag("guest");
  second->setTag("guest");
  scene.load();
  scene.updateContent();
  EXPECT_EQ(sees.count(), 1) << "also while the scene does not play";
  EXPECT_EQ(sees.nearest(), "First");
  EXPECT_FLOAT_EQ(sees.nearestDistance(), 3.0f);

  scene.start();
  EXPECT_EQ(sees.entered(), 0);
  scene.updateContent();
  EXPECT_EQ(sees.entered(), 1) << "it was there from the first";
  EXPECT_EQ(sees.lastEntered(), "First");

  second->transform().setPosition(PhVector3f(0.0f, 0.0f, 3.0f));
  scene.updateContent();
  EXPECT_EQ(sees.count(), 2);
  EXPECT_EQ(sees.nearest(), "Second");
  EXPECT_EQ(namesOf(sees.nodes()), (Names{"Second", "First"}));
  EXPECT_EQ(sees.entered(), 2);
  EXPECT_EQ(sees.lastEntered(), "Second");
  EXPECT_EQ(sees.left(), 0);

  scene.rootNode()->takeChild(first);
  scene.updateContent();
  EXPECT_EQ(sees.count(), 1);
  EXPECT_EQ(sees.left(), 1);
  EXPECT_EQ(sees.lastLeft(), "First") << "though it is no more";
  guard->transform().setPosition(PhVector3f(100.0f, 0.0f, 0.0f));
  scene.updateContent();
  EXPECT_EQ(sees.count(), 0);
  EXPECT_EQ(sees.nearest(), "");
  EXPECT_FLOAT_EQ(sees.nearestDistance(), 5.0f);
  EXPECT_EQ(sees.left(), 2);
  EXPECT_EQ(sees.entered(), 2);
  scene.stop();
}