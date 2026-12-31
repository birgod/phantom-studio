#include <PhEngine.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <scene/3d/PhDrawList3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhVisibleRangeComponent3d.hpp>

#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// What a PhVisibleRangeComponent3d leaves out, by how far off it is seen from.
namespace {

using Names = std::vector<std::string>;

class PhVisibleRange : public ::testing::Test {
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
  PhNode3d *cube(const char *name, PhNode3d *under = nullptr) {
    PhNode3d *node = (under ? under : scene.rootNode())->createChild(name);
    give<PhMeshComponent3d>(node).setMesh(mesh);
    give<PhMeshRendererComponent3d>(node).setMaterialAt(0, material);
    return node;
  }
  static PhVisibleRangeComponent3d &range(PhNode3d *node, float from,
                                          float to) {
    auto &made = give<PhVisibleRangeComponent3d>(node);
    made.setFrom(from);
    made.setTo(to);
    return made;
  }

  static Names meshesOf(const std::vector<PhDrawList3d::Shown> &shown) {
    Names names;
    for (const auto &each : shown)
      if (each.mesh.mesh)
        names.push_back(each.component->node()->name());
    return names;
  }
  // From so far along x.
  Names seenFrom(float x) {
    const PhVector3f eye(x, 0.0f, 0.0f);
    PhDrawList3d::Wanted wanted;
    wanted.eye = &eye;
    const Names names =
        meshesOf(list.inPass(scene, PhRender3dPass::Opaque, wanted));
    EXPECT_EQ(meshesOf(list.inDepth(scene, wanted)), names);
    Names hit;
    for (const PhComponent3d *each :
         list.along(scene, eye, PhVector3f(-1.0f, 0.0f, 0.0f), &eye))
      if (dynamic_cast<const PhMeshComponent3d *>(each))
        hit.push_back(each->node()->name());
    EXPECT_EQ(hit, names);
    return names;
  }
  Names casting(std::span<const PhVector3f> eyes) {
    Names names;
    for (const auto &each : list.casters(scene, true, eyes))
      if (!each.isAsked)
        names.push_back(each.component->node()->name());
    return names;
  }

  std::shared_ptr<PhMesh3dResource> mesh = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f));
  std::shared_ptr<PhUnlitMaterial3dResource> material =
      std::make_shared<PhUnlitMaterial3dResource>();
  PhScene3d scene;
  PhDrawList3d list;
};

} // namespace

TEST_F(PhVisibleRange, WhereOneEndsTheOtherBegins) {
  PhNode3d *fine = cube("Near"), *rough = cube("Far");
  auto &close = range(fine, 0.0f, 80.0f);
  range(rough, 80.0f, 0.0f);
  scene.load();
  EXPECT_EQ(seenFrom(0.0f), Names{"Near"});
  EXPECT_EQ(seenFrom(79.99f), Names{"Near"});
  EXPECT_EQ(seenFrom(80.0f), Names{"Far"});
  EXPECT_EQ(seenFrom(5000.0f), Names{"Far"});
  // Nobody in particular looks.
  EXPECT_EQ(meshesOf(list.inPass(scene, PhRender3dPass::Opaque, {})),
            (Names{"Near", "Far"}));

  close.setTo(100.0f);
  EXPECT_EQ(seenFrom(90.0f), (Names{"Near", "Far"}));
  close.setEnabled(false);
  EXPECT_EQ(seenFrom(5000.0f), (Names{"Near", "Far"}));
  close.setEnabled(true);
  EXPECT_EQ(seenFrom(5000.0f), Names{"Far"});
  // It goes along with its node.
  fine->transform().setPosition(PhVector3f(4950.0f, 0.0f, 0.0f));
  EXPECT_EQ(seenFrom(5000.0f), (Names{"Near", "Far"}));
  fine->removeComponent(&close);
  EXPECT_EQ(seenFrom(10000.0f), (Names{"Near", "Far"}));
}

TEST_F(PhVisibleRange, ItIsForAllUnderItAndWithinAnother) {
  PhNode3d *house = scene.rootNode()->createChild("House");
  cube("Wall", house);
  // Set back from the house, whose own distance counts for it all the same.
  PhNode3d *chair = cube("Chair", house);
  chair->transform().setPosition(PhVector3f(-10.0f, 0.0f, 0.0f));
  cube("Cushion", chair);
  cube("Hill");
  range(house, 0.0f, 100.0f);
  range(chair, 0.0f, 30.0f);
  scene.load();
  EXPECT_EQ(seenFrom(19.0f), (Names{"Wall", "Chair", "Cushion", "Hill"}));
  EXPECT_EQ(seenFrom(21.0f), (Names{"Wall", "Hill"}));
  EXPECT_EQ(seenFrom(100.0f), Names{"Hill"});
  // One within that would show further off does not.
  chair->getComponent<PhVisibleRangeComponent3d>()->setTo(1000.0f);
  EXPECT_EQ(seenFrom(100.0f), Names{"Hill"});
}

TEST_F(PhVisibleRange, AShadowFallsWhileOneSeesWhatCastsIt) {
  range(cube("Near"), 0.0f, 10.0f);
  range(cube("Far"), 10.0f, 0.0f);
  scene.load();
  const PhVector3f close(5.0f, 0.0f, 0.0f), away(50.0f, 0.0f, 0.0f);
  EXPECT_EQ(casting(std::vector{close}), Names{"Near"});
  EXPECT_EQ(casting(std::vector{away}), Names{"Far"});
  EXPECT_EQ(casting(std::vector{away, close}), (Names{"Near", "Far"}));
  EXPECT_EQ(casting({}), (Names{"Near", "Far"})) << "before anyone looked";
}

TEST_F(PhVisibleRange, WhatIsNotSeenIsNotClickedOn) {
  PhNode3d *fine = cube("Near");
  range(fine, 0.0f, 10.0f);
  PhNode3d *wall = cube("Wall");
  wall->transform().setPosition(PhVector3f(0.0f, 0.0f, 20.0f));
  wall->transform().setScale(PhVector3f(10.0f, 10.0f, 1.0f));
  PhNode3d *eye = scene.rootNode()->createChild("Camera");
  auto &camera = give<PhCameraComponent3d>(eye);
  scene.load();
  const auto clicked = [&] {
    return scene.pickNode(100.0f, 100.0f, camera, 200, 200);
  };
  const auto framed = [&] {
    return scene.pickNodesInRect({0.0f, 0.0f}, {200.0f, 200.0f}, camera, 200,
                                 200);
  };
  eye->transform().setPosition(PhVector3f(0.0f, 0.0f, -5.0f));
  EXPECT_EQ(clicked(), fine);
  EXPECT_EQ(framed(), (std::vector<PhNode3d *>{fine, wall}));
  eye->transform().setPosition(PhVector3f(0.0f, 0.0f, -15.0f));
  EXPECT_EQ(clicked(), wall);
  EXPECT_EQ(framed(), std::vector<PhNode3d *>{wall});
}

// The editor's drawing of a light, say; but not of what is selected.
TEST_F(PhVisibleRange, WhatIsNotAMeshIsLeftOutToo) {
  PhNode3d *lamp = scene.rootNode()->createChild("Lamp");
  auto &light = give<PhLightComponent3d>(lamp);
  auto &ends = range(lamp, 0.0f, 10.0f);
  scene.load();
  const PhVector3f close(5.0f, 0.0f, 0.0f), away(50.0f, 0.0f, 0.0f);
  const std::vector<PhComponent3d *> both{&light, &ends};
  EXPECT_EQ(list.gizmos(scene), both);
  EXPECT_EQ(list.gizmos(scene, &close), both);
  EXPECT_TRUE(list.gizmos(scene, &away).empty());
  PhNode3d *const selected[] = {lamp};
  EXPECT_EQ(list.gizmos(scene, &away, selected), both);
  EXPECT_EQ(scene.lights().size(), 1u) << "it shines on";
}

TEST_F(PhVisibleRange, SaysWhatItDoes) {
  PhVisibleRangeComponent3d range;
  EXPECT_TRUE(range.shows(0.0f));
  EXPECT_TRUE(range.shows(1e6f));
  EXPECT_EQ(range.status().severity, PhSeverity::Info);
  range.setFrom(10.0f);
  EXPECT_FALSE(range.shows(9.0f));
  EXPECT_TRUE(range.shows(10.0f));
  EXPECT_EQ(range.status().severity, PhSeverity::Ok);
  range.setTo(10.0f);
  EXPECT_FALSE(range.shows(10.0f));
  EXPECT_EQ(range.status().severity, PhSeverity::Warning);
  range.setTo(-5.0f);
  EXPECT_EQ(range.to(), 0.0f);
  range.setFrom(std::numeric_limits<float>::quiet_NaN());
  EXPECT_EQ(range.from(), 0.0f);
  EXPECT_TRUE(range.shows(std::numeric_limits<float>::quiet_NaN()));
}
