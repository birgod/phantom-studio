#include <core/PhBase64.hpp>
#include <math/PhMatrix.hpp>
#include <os/PhFilePath.hpp>
#include <scene/3d/PhHumanoid3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhHumanoidComponent3d.hpp>
#include <scene/3d/components/PhRetargetComponent3d.hpp>
#include "PhVrmComponent3d.hpp"
#include "PhVrmContainer3dResource.hpp"
#include "PhVrmModel.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <Eigen/Dense>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace {

using Bone = PhHumanoidBone;
using Json = nlohmann::json;
namespace fs = std::filesystem;

// A glTF binary of `json` alone: no buffers, so no meshes.
fs::path writeGlb(const std::string &name, const Json &json) {
  std::string text = json.dump();
  text.resize((text.size() + 3) / 4 * 4, ' ');
  const uint32_t header[5] = {0x46546C67, 2,
                              static_cast<uint32_t>(20 + text.size()),
                              static_cast<uint32_t>(text.size()), 0x4E4F534A};
  const fs::path path = fs::temp_directory_path() / name;
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char *>(header), sizeof header);
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
  return path;
}

// A VRM 0.x skeleton whose nodes are listed out of the order the hierarchy
// gives them (the upper arm before the hips), whose thumb is named as Unity
// names it, and with an accessory named "Chest" the VRM does not call a bone.
// It draws a triangle: a glTF that draws nothing comes without its hierarchy.
Json legacySkeleton() {
  Json nodes = Json::array();
  const auto node = [&](const char *name, std::vector<float> at,
                        std::vector<int> children) {
    Json n = {{"name", name}, {"translation", at}};
    if (!children.empty())
      n["children"] = children;
    nodes.push_back(n);
  };
  node("Root", {0, 0, 0}, {3, 7});                 // 0
  node("J_Bip_L_UpperArm", {-0.2f, 0.3f, 0}, {2}); // 1
  node("J_Bip_L_Thumb1", {-0.3f, 0, 0}, {});       // 2
  node("J_Bip_C_Hips", {0, 1, 0}, {4});            // 3
  node("J_Bip_C_Spine", {0, 0.1f, 0}, {5, 1});     // 4
  node("J_Bip_C_Head", {0, 0.4f, 0}, {6});         // 5
  node("Chest", {0, 0.1f, 0.1f}, {});              // 6
  node("Body", {0, 0, 0}, {});                     // 7
  nodes[7]["mesh"] = 0;
  const float triangle[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
  const std::string data =
      "data:application/octet-stream;base64," +
      phBase64Encode(reinterpret_cast<const uint8_t *>(triangle),
                     sizeof triangle);
  Json bones = Json::array();
  for (const auto &[bone, index] :
       std::vector<std::pair<const char *, int>>{{"hips", 3},
                                                 {"spine", 4},
                                                 {"head", 5},
                                                 {"leftUpperArm", 1},
                                                 {"leftThumbProximal", 2}})
    bones.push_back({{"bone", bone}, {"node", index}});
  return {{"asset", {{"version", "2.0"}}},
          {"scene", 0},
          {"scenes", {{{"nodes", {0}}}}},
          {"nodes", nodes},
          {"meshes", {{{"primitives", {{{"attributes", {{"POSITION", 0}}}}}}}}},
          {"accessors",
           {{{"bufferView", 0},
             {"componentType", 5126},
             {"count", 3},
             {"type", "VEC3"},
             {"min", {0, 0, 0}},
             {"max", {1, 1, 0}}}}},
          {"bufferViews", {{{"buffer", 0}, {"byteLength", sizeof triangle}}}},
          {"buffers", {{{"byteLength", sizeof triangle}, {"uri", data}}}},
          {"extensionsUsed", {"VRM"}},
          {"extensions",
           {{"VRM",
             {{"specVersion", "0.0"},
              {"meta",
               {{"title", "Skeleton"},
                {"author", "Someone"},
                {"commercialUssageName", "Disallow"},
                {"licenseName", "CC_BY"}}},
              {"humanoid", {{"humanBones", bones}}}}}}}};
}

std::unique_ptr<PhNode3d> build(const PhVrmContainer3dResource &container) {
  return std::unique_ptr<PhNode3d>(
      PhScene3dArchive::instantiateContainer(container));
}

} // namespace

TEST(PhVrmModel, ReadsVrm1sHumanoidAndTerms) {
  const Json json = {{"nodes", Json::array({Json::object(), Json::object()})},
                     {"extensions",
                      {{"VRMC_vrm",
                        {{"specVersion", "1.0"},
                         {"meta",
                          {{"name", "Avatar"},
                           {"authors", {"A", "B"}},
                           {"allowRedistribution", false},
                           {"commercialUsage", "personalNonProfit"}}},
                         {"humanoid",
                          {{"humanBones",
                            {{"hips", {{"node", 0}}},
                             {"leftThumbProximal", {{"node", 1}}},
                             {"head", {{"node", 7}}}}}}}}}}}};
  const auto vrm = phParseVrm(json.dump());
  ASSERT_TRUE(vrm);
  EXPECT_FALSE(vrm->legacy);
  EXPECT_EQ(vrm->specVersion, "1.0");
  EXPECT_EQ(vrm->meta.name, "Avatar");
  EXPECT_EQ(vrm->meta.authors, (std::vector<std::string>{"A", "B"}));
  EXPECT_EQ(vrm->meta.terms.at("allowRedistribution"), "false");
  EXPECT_EQ(vrm->meta.terms.at("commercialUsage"), "personalNonProfit");
  EXPECT_EQ(vrm->bones[static_cast<size_t>(Bone::Hips)], 0);
  // 1.0's own thumb names, not shifted.
  EXPECT_EQ(vrm->bones[static_cast<size_t>(Bone::LeftThumbProximal)], 1);
  // A node the file does not have.
  EXPECT_EQ(vrm->bones[static_cast<size_t>(Bone::Head)], -1);
}

TEST(PhVrmModel, AGltfWithoutVrmIsNone) {
  EXPECT_FALSE(phParseVrm(R"({"asset":{"version":"2.0"}})"));
  EXPECT_FALSE(phParseVrm("not json"));
}

// The bones are named by the file's node indices, which the model's hierarchy
// does not keep in order: read them as the hierarchy's and the upper arm lands
// on whatever came first.
TEST(PhVrmContainer3dResource, BuildsTheHumanoidTheFileNames) {
  const fs::path path =
      writeGlb("PhantomVRMTest-skeleton.vrm", legacySkeleton());
  PhVrmContainer3dResource container;
  ASSERT_TRUE(container.loadFromFile(PhFilePath::toUtf8(path)));
  const auto vrm = container.getVrm();
  ASSERT_TRUE(vrm);
  EXPECT_TRUE(vrm->legacy);
  EXPECT_EQ(vrm->meta.name, "Skeleton");
  EXPECT_EQ(vrm->meta.authors, std::vector<std::string>{"Someone"});
  EXPECT_EQ(vrm->meta.terms.at("commercialUssageName"), "Disallow");

  auto root = build(container);
  ASSERT_NE(root, nullptr);
  auto *component = root->getComponent<PhVrmComponent3d>();
  ASSERT_NE(component, nullptr);
  EXPECT_EQ(component->getModel().get(), &container);
  EXPECT_EQ(component->getName(), "Skeleton");
  EXPECT_EQ(component->getStatus().severity, PhSeverity::Ok);

  auto *humanoid = root->getComponent<PhHumanoidComponent3d>();
  ASSERT_NE(humanoid, nullptr);
  EXPECT_EQ(humanoid->getBones().at("leftUpperArm"),
            "Root/J_Bip_C_Hips/J_Bip_C_Spine/J_Bip_L_UpperArm");
  const PhHumanoidFigure3d &figure = humanoid->figure();
  const auto at = [&](Bone b) { return figure.nodes[static_cast<size_t>(b)]; };
  ASSERT_NE(at(Bone::LeftUpperArm), nullptr);
  EXPECT_EQ(at(Bone::LeftUpperArm)->getName(), "J_Bip_L_UpperArm");
  ASSERT_NE(at(Bone::Hips), nullptr);
  EXPECT_EQ(at(Bone::Hips)->getName(), "J_Bip_C_Hips");
  // Unity's proximal thumb is 1.0's metacarpal.
  ASSERT_NE(at(Bone::LeftThumbMetacarpal), nullptr);
  EXPECT_EQ(at(Bone::LeftThumbMetacarpal)->getName(), "J_Bip_L_Thumb1");
  EXPECT_EQ(at(Bone::LeftThumbProximal), nullptr);
  // Not guessed from its name: the VRM says it has no chest.
  EXPECT_EQ(at(Bone::Chest), nullptr);
  fs::remove(path);
}

TEST(PhVrmContainer3dResource, AGlbWithoutVrmIsAPlainModel) {
  Json json = legacySkeleton();
  json.erase("extensions");
  json.erase("extensionsUsed");
  const fs::path path = writeGlb("PhantomVRMTest-plain.vrm", json);
  PhVrmContainer3dResource container;
  ASSERT_TRUE(container.loadFromFile(PhFilePath::toUtf8(path)));
  EXPECT_FALSE(container.getVrm());
  auto root = build(container);
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(root->getComponent<PhVrmComponent3d>(), nullptr);
  fs::remove(path);
}

// Avatars from the user's own assets: set PHANTOM_VRM to a .vrm, or a folder
// of them. Each stands facing the engine's front with every bone it names, and
// a second of it follows the first through a retarget.
TEST(PhVrmContainer3dResource, RealAvatarsStandAndFollow) {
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
  ASSERT_FALSE(files.empty());

  for (const fs::path &file : files) {
    SCOPED_TRACE(file.string());
    PhVrmContainer3dResource container;
    ASSERT_TRUE(container.loadFromFile(PhFilePath::toUtf8(file)));
    const auto vrm = container.getVrm();
    ASSERT_TRUE(vrm);

    PhNode3d world{"World"};
    PhNode3d *source = world.addChild(build(container));
    PhNode3d *target = world.addChild(build(container));
    ASSERT_NE(source, nullptr);
    ASSERT_NE(target, nullptr);
    target->transform().setPosition(PhVector3f(1, 0, 0));

    const PhHumanoidFigure3d &figure =
        source->getComponent<PhHumanoidComponent3d>()->figure();
    size_t named = 0;
    for (size_t b = 0; b < kPhHumanoidBoneCount; ++b)
      if (vrm->bones[b] >= 0) {
        ++named;
        EXPECT_NE(figure.nodes[b], nullptr)
            << phHumanoidBoneName(static_cast<Bone>(b));
      }
    EXPECT_GE(named, 15u); // the bones VRM requires

    // In the root's frame.
    const auto inRoot = [](const PhNode3d &root, Bone b) {
      const auto &nodes = const_cast<PhNode3d &>(root)
                              .getComponent<PhHumanoidComponent3d>()
                              ->figure()
                              .nodes;
      const Eigen::Matrix4f m =
          root.getWorldMatrix().toEigen().inverse() *
          nodes[static_cast<size_t>(b)]->getWorldMatrix().toEigen();
      return Eigen::Vector3f(m.topRightCorner<3, 1>());
    };
    // Facing +z, so its left is -x; standing, head over hips.
    EXPECT_LT(inRoot(*source, Bone::LeftUpperLeg).x(), 0.0f);
    EXPECT_GT(inRoot(*source, Bone::Head).y(), inRoot(*source, Bone::Hips).y());

    auto retargetComponent = std::make_shared<PhRetargetComponent3d>();
    PhRetargetComponent3d *retarget = retargetComponent.get();
    target->addComponent(retargetComponent);
    retarget->setSource(PhRef<PhNode3d>(source));
    world.load();
    retarget->updateContent(); // taken up at rest

    // The arm down from the T pose; the other follows.
    PhNode3d *arm = figure.nodes[static_cast<size_t>(Bone::LeftUpperArm)];
    arm->transform().setRotation(PhQuaternionf(
        Eigen::Quaternionf(Eigen::AngleAxisf(1.2f, Eigen::Vector3f::UnitZ()))));
    retarget->updateContent();
    const auto direction = [&](const PhNode3d &root) {
      return Eigen::Vector3f(inRoot(root, Bone::LeftLowerArm) -
                             inRoot(root, Bone::LeftUpperArm))
          .normalized();
    };
    EXPECT_GT(direction(*source).dot(direction(*target)), 0.999f);
    EXPECT_LT(direction(*target).y(), -0.5f); // it did go down
  }
}
