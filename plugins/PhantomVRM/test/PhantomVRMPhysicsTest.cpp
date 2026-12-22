#include <os/PhFilePath.hpp>
#include <scene/3d/PhNode3d.hpp>
#include PH_VRM_PROVIDER_HEADER
#include "PhTestProviders.hpp"
#include "PhVrmContainer3dResource.hpp"
#include "PhVrmSpringBoneComponent3d.hpp"
#include "PhVrmTestAvatar.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <Eigen/Dense>
#include <gtest/gtest.h>

// The springs swayed by a physics backend instead of VRM's verlet -- built
// once per backend (PH_VRM_BACKEND, its provider PH_VRM_PROVIDER): the same
// avatar's hair, out behind its head, falls under its gravity as the
// backend's bodies carry it.
namespace {

using namespace phVrmTest;

Eigen::Vector3f worldAt(const PhNode3d &node) {
  return Eigen::Vector3f(node.worldMatrix().toEigen().col(3).head<3>());
}

void step(PhVrmSpringBoneComponent3d &springs, double dt) {
  springs.peelPose();
  springs.sway(dt);
}

} // namespace

TEST(PhVrmSpringPhysics, SwaysTheHairOnItsBonesAndOffTheCollider) {
  PhTestProviders providers;
  providers.add(std::make_shared<PH_VRM_PROVIDER>());
  // Each backend's executable its own file: ctest runs them at once.
  const fs::path path = writeGlb("PhantomVRMPhysicsTest-" PH_VRM_BACKEND ".vrm",
                                 legacySkeleton());
  PhVrmContainer3dResource container;
  ASSERT_TRUE(container.loadFromFile(PhFilePath::toUtf8(path)));
  PhNode3d world{"World"};
  PhNode3d *avatar = world.addChild(build(container));
  ASSERT_NE(avatar, nullptr);
  auto *springs = avatar->getComponent<PhVrmSpringBoneComponent3d>();
  ASSERT_NE(springs, nullptr);
  springs->setSolver(PH_VRM_BACKEND);
  world.loadNode();

  const std::string head = "Root/J_Bip_C_Hips/J_Bip_C_Spine/J_Bip_C_Head";
  PhNode3d *mid = avatar->findByPath(head + "/J_Sec_Hair1/J_Sec_Hair2");
  PhNode3d *tip =
      avatar->findByPath(head + "/J_Sec_Hair1/J_Sec_Hair2/J_Sec_Hair3");
  ASSERT_TRUE(mid && tip);
  const Eigen::Vector3f tipAtRest = worldAt(*tip);
  const Eigen::Vector3f collider =
      worldAt(*avatar->findByPath(head)) + Eigen::Vector3f(0, -0.15f, -0.3f);

  step(*springs, 0.0);
  EXPECT_NE(springs->status().message.find(std::string("by ") + PH_VRM_BACKEND),
            std::string::npos)
      << springs->status().message;
  EXPECT_LT((worldAt(*tip) - tipAtRest).norm(), 1e-4f) << "built at rest";
  float deepest = 0.0f;
  for (int i = 0; i < 240; ++i) {
    step(*springs, 1.0 / 60.0);
    ASSERT_TRUE(worldAt(*tip).allFinite()) << "step " << i;
    // The bone the ball joint holds at its length.
    EXPECT_NEAR((worldAt(*tip) - worldAt(*mid)).norm(), 0.15f, 2e-3f)
        << "step " << i;
    deepest = std::max(deepest, 0.12f - (worldAt(*tip) - collider).norm());
  }
  EXPECT_LT(worldAt(*tip).y(), tipAtRest.y() - 0.05f) << "it fell";
  EXPECT_LT(deepest, 0.02f) << "the collider kept it out";

  // A backend there is not: VRM's own, and it says so.
  springs->setSolver("no such backend");
  step(*springs, 1.0 / 60.0);
  EXPECT_EQ(springs->status().severity, PhSeverity::Warning);
  world.unloadNode();
  fs::remove(path);
}

// Avatars from the user's own assets (PHANTOM_VRM, a .vrm or a folder of
// them), swayed by the backend as their body moves: nowhere flying apart.
TEST(PhVrmSpringPhysics, SwaysRealAvatars) {
  const char *where = std::getenv("PHANTOM_VRM");
  if (!where || !*where)
    GTEST_SKIP() << "set PHANTOM_VRM to a .vrm or a folder of them";
  std::vector<fs::path> files;
  if (fs::is_directory(where)) {
    for (const auto &entry : fs::directory_iterator(where))
      if (entry.path().extension() == ".vrm")
        files.push_back(entry.path());
  } else {
    files.emplace_back(where);
  }
  PhTestProviders providers;
  providers.add(std::make_shared<PH_VRM_PROVIDER>());
  for (const fs::path &file : files) {
    SCOPED_TRACE(file.string());
    PhVrmContainer3dResource container;
    ASSERT_TRUE(container.loadFromFile(PhFilePath::toUtf8(file)));
    PhNode3d world{"World"};
    PhNode3d *avatar = world.addChild(build(container));
    auto *springs = avatar->getComponent<PhVrmSpringBoneComponent3d>();
    ASSERT_NE(springs, nullptr);
    springs->setSolver(PH_VRM_BACKEND);
    world.loadNode();
    step(*springs, 0.0);
    const auto started = std::chrono::steady_clock::now();
    for (int i = 0; i < 120; ++i) {
      if (i < 20)
        avatar->transform().setPosition(PhVector3f(0.02f * (i + 1), 0, 0));
      step(*springs, 1.0 / 60.0);
    }
    const double perStep = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - started)
                               .count() /
                           120.0;
    EXPECT_EQ(springs->status().severity, PhSeverity::Ok)
        << springs->status().message;
    std::function<void(PhNode3d &)> finite = [&](PhNode3d &node) {
      ASSERT_TRUE(node.worldMatrix().toEigen().allFinite()) << node.name();
      for (auto *child : node.children())
        finite(*child);
    };
    finite(*avatar);
    std::cout << container.vrm()->meta.name << ": " << springs->status().message
              << " " << perStep << " ms a step\n";
    world.unloadNode();
  }
}
