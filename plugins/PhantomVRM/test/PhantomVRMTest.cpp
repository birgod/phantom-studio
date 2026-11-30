#include <core/PhBase64.hpp>
#include <core/PhMesh3d.hpp>
#include <device/sensor/PhSensors.hpp>
#include <math/PhMatrix.hpp>
#include <os/PhFilePath.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <scene/3d/PhHumanoid3d.hpp>
#include <scene/3d/PhKinematics3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhHumanoidComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhMorphTargetsComponent3d.hpp>
#include <scene/3d/components/PhRetargetComponent3d.hpp>
#include "PhVrmComponent3d.hpp"
#include "PhVrmContainer3dResource.hpp"
#include "PhVrmExpressionsComponent3d.hpp"
#include "PhVrmFace.hpp"
#include "PhVrmLookAtComponent3d.hpp"
#include "PhVrmMToonMaterial3dResource.hpp"
#include "PhVrmModel.hpp"
#include "PhVrmSpring.hpp"
#include "PhVrmSpringBoneComponent3d.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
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

// A glTF binary of `json` alone, its buffers in it as data URIs.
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
// It draws a triangle in MToon, whose one blend shape lifts a corner, which the
// expressions "a" (all of it) and "Half" move, looks with its eyes, and has
// hair straight out behind its head -- a chain with a branch -- that sways
// under gravity, kept off a collider below it.
// Something has to be drawn: a glTF that draws nothing comes without its
// hierarchy.
Json legacySkeleton() {
  Json nodes = Json::array();
  const auto node = [&](const char *name, std::vector<float> at,
                        std::vector<int> children) {
    Json n = {{"name", name}, {"translation", at}};
    if (!children.empty())
      n["children"] = children;
    nodes.push_back(n);
  };
  node("Root", {0, 0, 0}, {3, 7});                      // 0
  node("J_Bip_L_UpperArm", {-0.2f, 0.3f, 0}, {2});      // 1
  node("J_Bip_L_Thumb1", {-0.3f, 0, 0}, {});            // 2
  node("J_Bip_C_Hips", {0, 1, 0}, {4});                 // 3
  node("J_Bip_C_Spine", {0, 0.1f, 0}, {5, 1});          // 4
  node("J_Bip_C_Head", {0, 0.4f, 0}, {6, 8, 9, 10});    // 5
  node("Chest", {0, 0.1f, 0.1f}, {});                   // 6
  node("Body", {0, 0, 0}, {});                          // 7
  node("J_Adj_L_FaceEye", {-0.03f, 0.06f, -0.05f}, {}); // 8
  node("J_Adj_R_FaceEye", {0.03f, 0.06f, -0.05f}, {});  // 9
  // glTF's +z is behind a 0.x avatar.
  node("J_Sec_Hair1", {0, 0.1f, 0.05f}, {11, 13}); // 10
  node("J_Sec_Hair2", {0, 0, 0.15f}, {12});        // 11
  node("J_Sec_Hair3", {0, 0, 0.15f}, {});          // 12
  node("J_Sec_Hair2b", {0.05f, 0, 0.1f}, {});      // 13
  nodes[7]["mesh"] = 0;
  // The triangle, then its blend shape: the third corner up by 1.
  const float buffer[18] = {0, 0, 0, 1, 0, 0, 0, 1, 0,
                            0, 0, 0, 0, 0, 0, 0, 1, 0};
  const std::string data =
      "data:application/octet-stream;base64," +
      phBase64Encode(reinterpret_cast<const uint8_t *>(buffer), sizeof buffer);
  const auto accessor = [](int view, std::vector<float> max) {
    return Json{{"bufferView", view}, {"componentType", 5126}, {"count", 3},
                {"type", "VEC3"},     {"min", {0, 0, 0}},      {"max", max}};
  };
  Json bones = Json::array();
  for (const auto &[bone, index] :
       std::vector<std::pair<const char *, int>>{{"hips", 3},
                                                 {"spine", 4},
                                                 {"head", 5},
                                                 {"leftUpperArm", 1},
                                                 {"leftThumbProximal", 2},
                                                 {"leftEye", 8},
                                                 {"rightEye", 9}})
    bones.push_back({{"bone", bone}, {"node", index}});
  return {
      {"asset", {{"version", "2.0"}}},
      {"scene", 0},
      {"scenes", {{{"nodes", {0}}}}},
      {"nodes", nodes},
      {"meshes",
       {{{"primitives",
          {{{"attributes", {{"POSITION", 0}}},
            {"material", 0},
            {"targets", {{{"POSITION", 1}}}}}}}}}},
      {"materials",
       {{{"name", "Skin"},
         {"alphaMode", "MASK"},
         {"alphaCutoff", 0.4},
         {"doubleSided", true}}}},
      {"accessors", {accessor(0, {1, 1, 0}), accessor(1, {0, 1, 0})}},
      {"bufferViews",
       {{{"buffer", 0}, {"byteLength", 36}},
        {{"buffer", 0}, {"byteOffset", 36}, {"byteLength", 36}}}},
      {"buffers", {{{"byteLength", sizeof buffer}, {"uri", data}}}},
      {"extensionsUsed", {"VRM"}},
      {"extensions",
       {{"VRM",
         {{"specVersion", "0.0"},
          {"meta",
           {{"title", "Skeleton"},
            {"author", "Someone"},
            {"commercialUssageName", "Disallow"},
            {"licenseName", "CC_BY"}}},
          {"humanoid", {{"humanBones", bones}}},
          {"blendShapeMaster",
           {{"blendShapeGroups",
             {{{"name", "A"},
               {"presetName", "a"},
               {"binds", {{{"mesh", 0}, {"index", 0}, {"weight", 100}}}}},
              {{"name", "Half"},
               {"presetName", "unknown"},
               {"binds", {{{"mesh", 0}, {"index", 0}, {"weight", 50}}}}}}}}},
          {"materialProperties",
           {{{"name", "Skin"},
             {"shader", "VRM/MToon"},
             {"floatProperties",
              {{"_ShadeToony", 0.9},
               {"_ShadeShift", -0.8},
               {"_OutlineWidthMode", 1},
               {"_OutlineWidth", 0.08},
               {"_OutlineColorMode", 0},
               {"_IndirectLightIntensity", 0.1}}},
             {"vectorProperties",
              {{"_ShadeColor", {0.5, 0.5, 0.5, 1}},
               {"_OutlineColor", {1, 0, 0, 1}},
               {"_MainTex", {0.1, 0.2, 2, 3}}}},
             {"textureProperties", Json::object()}}}},
          {"secondaryAnimation",
           {{"boneGroups",
             {{{"comment", "Hair"},
               {"stiffiness", 0.0},
               {"gravityPower", 1.0},
               {"gravityDir", {{"x", 0}, {"y", -1}, {"z", 0}}},
               {"dragForce", 0.4},
               {"center", -1},
               {"hitRadius", 0.02},
               {"bones", {10}},
               {"colliderGroups", {0}}}}},
            {"colliderGroups",
             // Unity's axes: -z is behind.
             {{{"node", 5},
               {"colliders",
                {{{"offset", {{"x", 0}, {"y", -0.15}, {"z", -0.3}}},
                  {"radius", 0.1}}}}}}}}},
          {"firstPerson",
           {{"firstPersonBone", 5},
            {"firstPersonBoneOffset", {{"x", 0}, {"y", 0.06}, {"z", 0}}},
            {"lookAtTypeName", "Bone"},
            {"lookAtHorizontalInner", {{"xRange", 90}, {"yRange", 8}}},
            {"lookAtHorizontalOuter", {{"xRange", 90}, {"yRange", 10}}},
            {"lookAtVerticalDown", {{"xRange", 90}, {"yRange", 10}}},
            {"lookAtVerticalUp", {{"xRange", 90}, {"yRange", 10}}}}}}}}}};
}

std::unique_ptr<PhNode3d> build(const PhVrmContainer3dResource &container) {
  return std::unique_ptr<PhNode3d>(
      PhScene3dArchive::instantiateContainer(container));
}

class FakeFace : public PhSensorSourceResource {
public:
  std::shared_ptr<PhExpressionSensor> face =
      std::make_shared<PhExpressionSensor>("Expressions");
  FakeFace() { setSensors({face}); }
};

// The drawn corner the blend shape lifts, or where it was bound.
float liftedCorner(PhMorphTargetsComponent3d &morphs) {
  morphs.morph();
  auto *mesh = morphs.getMorphedMesh();
  if (!mesh)
    return 1.0f;
  const auto *vertices = reinterpret_cast<const PhMesh3d::Vertex *>(
      mesh->getMesh()->getVertexData().data());
  return vertices[2].position.y();
}

PhVrmExpression expression(const char *name, bool binary = false) {
  PhVrmExpression out;
  out.name = name;
  out.preset = true;
  out.binary = binary;
  return out;
}

float angleBetween(const Eigen::Vector3f &a, const Eigen::Vector3f &b) {
  return std::acos(
             std::clamp(a.normalized().dot(b.normalized()), -1.0f, 1.0f)) *
         180.0f / 3.14159265f;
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

// A preview or a drop with no asset server reads the file itself: as a plain
// model it would have none of what VRM adds (and no codec for .vrm at all).
TEST(PhVrmContainer3dResource, AFileReadOutsideTheAssetsIsAVrmToo) {
  const fs::path path = writeGlb("PhantomVRMTest-loose.vrm", legacySkeleton());
  const auto container =
      PhSceneContainer3dResource::createFor(PhFilePath::toUtf8(path));
  ASSERT_NE(dynamic_cast<PhVrmContainer3dResource *>(container.get()), nullptr);
  ASSERT_TRUE(container->loadSource(PhFilePath::toUtf8(path)));
  auto root = build(static_cast<PhVrmContainer3dResource &>(*container));
  ASSERT_NE(root, nullptr);
  EXPECT_NE(root->getComponent<PhVrmComponent3d>(), nullptr);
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

// What shows is what VRM 1.0 says shows: binary expressions snap, a blocking
// expression holds its group at 0, blending ones fade it by their sum, and a
// binary expression overridden at all shows nothing.
TEST(PhVrmFace, MixesAsVrmSays) {
  PhVrmModel model;
  PhVrmExpression happy = expression("happy");
  happy.overrideBlink = PhVrmOverride::Block;
  happy.overrideMouth = PhVrmOverride::Blend;
  PhVrmExpression surprised = expression("surprised");
  surprised.overrideMouth = PhVrmOverride::Blend;
  PhVrmExpression blink = expression("blink");
  blink.overrideBlink = PhVrmOverride::Block; // its own group: no override
  model.expressions = {happy,
                       surprised,
                       blink,
                       expression("blinkLeft"),
                       expression("aa"),
                       expression("ih", true)};
  const auto mix = [&](std::vector<float> asked) {
    return phVrmMixExpressions(model, asked);
  };
  using V = std::vector<float>;
  EXPECT_EQ(mix({0, 0, 1, 0.5f, 0.8f, 0.6f}), (V{0, 0, 1, 0.5f, 0.8f, 1}));
  EXPECT_EQ(mix({0, 0, 1, 0.5f, 0.8f, 0.4f}), (V{0, 0, 1, 0.5f, 0.8f, 0}));
  const V half = mix({0.5f, 0, 1, 0.5f, 0.8f, 0.6f});
  EXPECT_EQ(half[2], 0.0f) << "blocked";
  EXPECT_EQ(half[3], 0.0f) << "blocked";
  EXPECT_FLOAT_EQ(half[4], 0.4f) << "faded by half";
  EXPECT_EQ(half[5], 0.0f) << "binary, and overridden";
  const V both = mix({0.5f, 0.7f, 0, 0, 0.8f, 0});
  EXPECT_EQ(both[4], 0.0f) << "faded by more than all of it";
  EXPECT_EQ(mix({2, -1, 0, 0, 0, 0})[0], 1.0f) << "0..1";
}

TEST(PhVrmFace, NamesFromVmcAndArKit) {
  EXPECT_EQ(phVrmExpressionAlias("A"), "aa");
  EXPECT_EQ(phVrmExpressionAlias("Blink_L"), "blinkLeft");
  EXPECT_EQ(phVrmExpressionAlias("JOY"), "happy");
  EXPECT_EQ(phVrmExpressionAlias("Sorrow"), "sad");
  EXPECT_EQ(phVrmExpressionAlias("eyeBlinkLeft"), "blinkLeft");
  EXPECT_EQ(phVrmExpressionAlias("jawOpen"), "aa");
  EXPECT_EQ(phVrmExpressionAlias("mouthSmileRight"), "happy");
  EXPECT_EQ(phVrmExpressionAlias("browInnerUp"), "");
}

// Yaw is towards the avatar's own left and pitch down, whichever way the
// version makes it face; each eye takes its outer range looking out.
TEST(PhVrmFace, GazeAndEyesAreTheAvatars) {
  PhVrmModel legacy; // faces +z, its left is -x
  legacy.legacy = true;
  PhVrmModel vrm1; // faces -z, its left is +x
  EXPECT_NEAR(phVrmGazeAt(legacy, {-1, 0, 1}).yaw, 45.0f, 1e-4f);
  EXPECT_NEAR(phVrmGazeAt(vrm1, {1, 0, -1}).yaw, 45.0f, 1e-4f);
  EXPECT_NEAR(phVrmGazeAt(vrm1, {-1, 0, -1}).yaw, -45.0f, 1e-4f);
  EXPECT_NEAR(phVrmGazeAt(legacy, {0, -1, 1}).pitch, 45.0f, 1e-4f);

  PhVrmLookAt lookAt;
  lookAt.horizontalInner = {90, 8};
  lookAt.horizontalOuter = {90, 10};
  lookAt.verticalUp = {90, 6};
  const PhVrmEyeTurns left = phVrmEyeTurns(lookAt, {45, -45});
  EXPECT_FLOAT_EQ(left.leftYaw, 5.0f);  // out
  EXPECT_FLOAT_EQ(left.rightYaw, 4.0f); // in
  EXPECT_FLOAT_EQ(left.pitch, -3.0f);   // up
  const PhVrmEyeTurns right = phVrmEyeTurns(lookAt, {-180, 0});
  EXPECT_FLOAT_EQ(right.leftYaw, -8.0f);
  EXPECT_FLOAT_EQ(right.rightYaw, -10.0f);
  EXPECT_FLOAT_EQ(phVrmMapRange({0, 3}, 0), 0.0f);
  EXPECT_FLOAT_EQ(phVrmMapRange({0, 3}, 1), 3.0f);

  for (const PhVrmModel *model : {&legacy, &vrm1}) {
    const Eigen::Vector3f ahead = model->forward().toEigen();
    const Eigen::Vector3f toLeft = phVrmEyeRotation(*model, 30, 0) * ahead;
    EXPECT_NEAR(toLeft.dot(model->left().toEigen()), 0.5f, 1e-5f);
    const Eigen::Vector3f down = phVrmEyeRotation(*model, 0, 30) * ahead;
    EXPECT_NEAR(down.y(), -0.5f, 1e-5f);
  }

  const auto looks = phVrmLookExpressions(
      {PhVrmLookAt::Type::Expression, {}, {90, 1}, {90, 1}, {90, 1}, {45, 1}},
      {-45, -90});
  EXPECT_FLOAT_EQ(looks.at("lookRight"), 0.5f);
  EXPECT_FLOAT_EQ(looks.at("lookLeft"), 0.0f);
  EXPECT_FLOAT_EQ(looks.at("lookUp"), 1.0f);
  EXPECT_FLOAT_EQ(looks.at("lookDown"), 0.0f);
}

TEST(PhVrmModel, ReadsVrm1sFace) {
  const Json json = {
      {"nodes", Json::array({Json::object(), Json::object()})},
      {"extensions",
       {{"VRMC_vrm",
         {{"specVersion", "1.0"},
          {"expressions",
           {{"preset",
             {{"happy",
               {{"morphTargetBinds",
                 {{{"node", 1}, {"index", 3}, {"weight", 0.5}},
                  {{"node", 9}, {"index", 0}, {"weight", 1}}}},
                {"materialColorBinds", {Json::object()}},
                {"overrideBlink", "block"},
                {"overrideMouth", "blend"}}}}},
            {"custom", {{"smirk", {{"isBinary", true}}}}}}},
          {"lookAt",
           {{"type", "expression"},
            {"offsetFromHeadBone", {0, 0.06, 0.02}},
            {"rangeMapVerticalUp",
             {{"inputMaxValue", 30}, {"outputScale", 0.8}}}}}}}}}};
  const auto vrm = phParseVrm(json.dump());
  ASSERT_TRUE(vrm);
  const auto *happy = vrm->findExpression("happy");
  ASSERT_NE(happy, nullptr);
  EXPECT_TRUE(happy->preset);
  ASSERT_EQ(happy->morphs.size(), 1u) << "a node the file does not have";
  EXPECT_EQ(happy->morphs[0].node, 1);
  EXPECT_EQ(happy->morphs[0].index, 3);
  EXPECT_FLOAT_EQ(happy->morphs[0].weight, 0.5f);
  EXPECT_EQ(happy->materialBinds, 1u);
  EXPECT_EQ(happy->overrideBlink, PhVrmOverride::Block);
  EXPECT_EQ(happy->overrideMouth, PhVrmOverride::Blend);
  EXPECT_EQ(happy->overrideLookAt, PhVrmOverride::None);
  const auto *smirk = vrm->findExpression("smirk");
  ASSERT_NE(smirk, nullptr);
  EXPECT_FALSE(smirk->preset);
  EXPECT_TRUE(smirk->binary);
  EXPECT_EQ(vrm->lookAt.type, PhVrmLookAt::Type::Expression);
  // glTF's depth, mirrored as the model is.
  EXPECT_FLOAT_EQ(vrm->lookAt.offset.z(), -0.02f);
  EXPECT_FLOAT_EQ(vrm->lookAt.verticalUp.inputMax, 30.0f);
  EXPECT_FLOAT_EQ(vrm->lookAt.verticalUp.outputScale, 0.8f);
  EXPECT_FLOAT_EQ(vrm->lookAt.verticalDown.outputScale, 1.0f)
      << "an expression's weight at most";
}

// 0.x's groups come as 1.0's expressions: its preset names, its binds by the
// nodes that draw the mesh, out of 1 rather than 100.
TEST(PhVrmModel, ReadsVrm0sFaceAsVrm1s) {
  const auto vrm = phParseVrm(legacySkeleton().dump());
  ASSERT_TRUE(vrm);
  const auto *aa = vrm->findExpression("aa");
  ASSERT_NE(aa, nullptr);
  EXPECT_TRUE(aa->preset);
  ASSERT_EQ(aa->morphs.size(), 1u);
  EXPECT_EQ(aa->morphs[0].node, 7);
  EXPECT_FLOAT_EQ(aa->morphs[0].weight, 1.0f);
  const auto *half = vrm->findExpression("Half");
  ASSERT_NE(half, nullptr);
  EXPECT_FALSE(half->preset);
  EXPECT_FLOAT_EQ(half->morphs[0].weight, 0.5f);
  EXPECT_EQ(vrm->lookAt.type, PhVrmLookAt::Type::Bone);
  EXPECT_FLOAT_EQ(vrm->lookAt.offset.y(), 0.06f);
  EXPECT_FLOAT_EQ(vrm->lookAt.horizontalInner.outputScale, 8.0f);
}

// VMC's "A" is the avatar's aa; the weights set show without a device; and
// switched off, the face is as the mesh has it.
TEST(PhVrmExpressionsComponent3d, ShowsTheDevicesFaceAndTheOneSet) {
  const fs::path path = writeGlb("PhantomVRMTest-face.vrm", legacySkeleton());
  PhVrmContainer3dResource container;
  ASSERT_TRUE(container.loadFromFile(PhFilePath::toUtf8(path)));
  auto root = build(container);
  ASSERT_NE(root, nullptr);
  auto *expressions = root->getComponent<PhVrmExpressionsComponent3d>();
  ASSERT_NE(expressions, nullptr);
  auto *morphs =
      root->findByPath("Root/Body")->getComponent<PhMorphTargetsComponent3d>();
  ASSERT_NE(morphs, nullptr);
  EXPECT_EQ(expressions->getWeights().size(), 2u) << "every expression listed";
  root->load();

  auto device = std::make_shared<FakeFace>();
  expressions->setDevice(PhRef<PhSensorSourceResource>(device));
  PhExpressionFrame frame;
  frame.weights = {{"A", 1.0f}, {"Joy", 1.0f}}; // the avatar has no happy
  device->face->publish(frame);
  expressions->lateUpdateContent();
  EXPECT_FLOAT_EQ(liftedCorner(*morphs), 2.0f)
      << expressions->getStatus().message;
  EXPECT_DOUBLE_EQ(expressions->getShown().at("aa"), 1.0);
  EXPECT_NE(expressions->getStatus().message.find("1 of the device's 2"),
            std::string::npos)
      << expressions->getStatus().message;

  expressions->setDevice({});
  expressions->setExpressionWeight("Half", 1.0);
  expressions->lateUpdateContent();
  EXPECT_FLOAT_EQ(liftedCorner(*morphs), 1.5f);
  EXPECT_EQ(morphs->getWeight("Target 0"), 0.0) << "nothing saved on the mesh";

  expressions->setEnabled(false);
  EXPECT_FLOAT_EQ(liftedCorner(*morphs), 1.0f);
  root->unload();
  fs::remove(path);
}

// Looking at something ahead and to its left, each eye turns its own way as
// far as its range says; with nothing to look at, back as they were.
TEST(PhVrmLookAtComponent3d, TheEyesTurnTowardsTheTarget) {
  const fs::path path = writeGlb("PhantomVRMTest-eyes.vrm", legacySkeleton());
  PhVrmContainer3dResource container;
  ASSERT_TRUE(container.loadFromFile(PhFilePath::toUtf8(path)));
  PhNode3d world{"World"};
  PhNode3d *avatar = world.addChild(build(container));
  ASSERT_NE(avatar, nullptr);
  avatar->transform().setPosition(PhVector3f(3, 0, 0)); // anywhere at all
  auto *lookAt = avatar->getComponent<PhVrmLookAtComponent3d>();
  ASSERT_NE(lookAt, nullptr);
  const auto vrm = container.getVrm();
  const Eigen::Vector3f ahead = vrm->forward().toEigen();
  const Eigen::Vector3f left = vrm->left().toEigen();
  // Between the eyes: the head (1.5 up), and the offset above it.
  const Eigen::Vector3f eyes(0, 1.56f, 0);
  PhNode3d *target = world.createChild("Target");
  target->transform().setPosition(PhVector3f(
      Eigen::Vector3f(Eigen::Vector3f(3, 0, 0) + eyes + ahead + left)));
  lookAt->setTarget(PhRef<PhNode3d>(target));
  world.load();
  lookAt->peelPose();
  lookAt->lateUpdateContent();
  EXPECT_NEAR(lookAt->getYaw(), 45.0, 1e-3) << lookAt->getStatus().message;
  EXPECT_NEAR(lookAt->getPitch(), 0.0, 1e-3);

  const auto &figure = avatar->getComponent<PhHumanoidComponent3d>()->figure();
  const auto facing = [&](Bone b) {
    const PhKinematicPose pose =
        phPoseInFrameOf(*avatar, *figure.nodes[static_cast<size_t>(b)]);
    return Eigen::Vector3f(
        (pose.rotation.toEigen() * ahead.cast<double>()).cast<float>());
  };
  EXPECT_NEAR(angleBetween(facing(Bone::LeftEye), ahead), 5.0f, 1e-3f);
  EXPECT_NEAR(angleBetween(facing(Bone::RightEye), ahead), 4.0f, 1e-3f);
  EXPECT_GT(facing(Bone::LeftEye).dot(left), 0.0f) << "to its left";

  lookAt->setTarget({});
  lookAt->peelPose();
  lookAt->lateUpdateContent();
  EXPECT_NEAR(angleBetween(facing(Bone::LeftEye), ahead), 0.0f, 1e-3f);
  world.unload();
  fs::remove(path);
}

// VRM's verlet: on as far as the drag lets it, back towards rest by the
// stiffness, down the gravity, at the bone's length, out of the colliders.
TEST(PhVrmSpring, StepsAsVrmSays) {
  using V = Eigen::Vector3d;
  PhVrmSpringJoint joint;
  joint.stiffness = 0.0;
  joint.gravityPower = 1.0;
  joint.dragForce = 0.0;
  const V head(0, 0, 0);
  // Out sideways, still: gravity takes it down, at its length.
  V previous(1, 0, 0), current(1, 0, 0);
  for (int i = 0; i < 30; ++i) {
    const V next = phVrmSpringStep(head, current, previous, V(1, 0, 0), 1.0,
                                   joint, 0.05, {});
    EXPECT_NEAR(next.norm(), 1.0, 1e-9);
    previous = current;
    current = next;
  }
  EXPECT_LT(current.y(), -0.5) << "it fell";

  // Stiff and weightless, it comes back to where it rests.
  joint.stiffness = 4.0;
  joint.gravityPower = 0.0;
  joint.dragForce = 0.5;
  previous = current = V(0, -1, 0);
  for (int i = 0; i < 200; ++i) {
    const V next = phVrmSpringStep(head, current, previous, V(1, 0, 0), 1.0,
                                   joint, 0.05, {});
    previous = current;
    current = next;
  }
  EXPECT_LT((current - V(1, 0, 0)).norm(), 0.05);

  // Out of a sphere by its radius and the joint's; out of a capsule along it.
  const PhVrmSpringShape sphere{V(1, -0.2, 0), V::Zero(), 0.15, false};
  const V pushed =
      phVrmSpringCollide(head, V(1, 0, 0), 1.0, 0.1, std::span(&sphere, 1));
  EXPECT_NEAR(pushed.norm(), 1.0, 1e-9);
  EXPECT_GT((pushed - sphere.a).norm(), 0.25 - 1e-3);
  const PhVrmSpringShape capsule{V(0.5, -0.1, -1), V(0.5, -0.1, 1), 0.2, true};
  const V out = phVrmSpringCollide(head, V(0.5, 0, 0.8), 2.0, 0.0,
                                   std::span(&capsule, 1));
  EXPECT_NEAR((out - head).norm(), 2.0, 1e-9);
  EXPECT_GT(out.y(), 0.0) << "pushed up off the capsule";
}

TEST(PhVrmModel, ReadsVrm1sSpringBones) {
  const Json json = Json::parse(R"({
    "nodes": [{}, {}, {}],
    "extensions": {
      "VRMC_vrm": {"specVersion": "1.0"},
      "VRMC_springBone": {
        "specVersion": "1.0",
        "colliders": [
          {"node": 0, "shape": {"sphere": {"offset": [0, 0, 1], "radius": 0.1}}},
          {"node": 9, "shape": {"sphere": {"radius": 1}}},
          {"node": 1, "shape": {"capsule": {"offset": [0, 0, 0], "radius": 0.05,
                                            "tail": [0, 0, 0.2]}}}
        ],
        "colliderGroups": [{"colliders": [0, 1, 2]}],
        "springs": [
          {"name": "Hair", "center": 7, "colliderGroups": [0],
           "joints": [{"node": 1, "gravityPower": 0.5, "gravityDir": [0, 0, 1],
                       "stiffness": 2},
                      {"node": 2}]},
          {"joints": [{"node": 1}]}
        ]
      }
    }
  })");
  const auto vrm = phParseVrm(json.dump());
  ASSERT_TRUE(vrm);
  ASSERT_EQ(vrm->colliders.size(), 2u) << "one on a node the file lacks";
  EXPECT_FLOAT_EQ(vrm->colliders[0].offset.z(), -1.0f) << "mirrored";
  EXPECT_EQ(vrm->colliders[1].shape, PhVrmCollider::Shape::Capsule);
  EXPECT_FLOAT_EQ(vrm->colliders[1].tail.z(), -0.2f);
  ASSERT_EQ(vrm->springs.size(), 1u) << "a chain of one joint sways nothing";
  const PhVrmSpring &hair = vrm->springs[0];
  EXPECT_EQ(hair.name, "Hair");
  EXPECT_EQ(hair.center, -1) << "a node the file lacks";
  EXPECT_EQ(hair.colliders, (std::vector<int>{0, 1}));
  ASSERT_EQ(hair.joints.size(), 2u);
  EXPECT_FLOAT_EQ(hair.joints[0].stiffness, 2.0f);
  EXPECT_FLOAT_EQ(hair.joints[0].gravityDir.z(), -1.0f);
  EXPECT_FLOAT_EQ(hair.joints[1].dragForce, 0.5f) << "1.0's default";
}

// 0.x sways every bone under a group's roots: as chains down the first
// children, a branch a chain of its own after, each ending 7 cm on.
TEST(PhVrmModel, ReadsVrm0sSecondaryAsChains) {
  const auto vrm = phParseVrm(legacySkeleton().dump());
  ASSERT_TRUE(vrm);
  ASSERT_EQ(vrm->springs.size(), 2u);
  const auto nodes = [](const PhVrmSpring &spring) {
    std::vector<int> out;
    for (const auto &joint : spring.joints)
      out.push_back(joint.node);
    return out;
  };
  EXPECT_EQ(nodes(vrm->springs[0]), (std::vector<int>{10, 11, 12, -1}));
  EXPECT_EQ(nodes(vrm->springs[1]), (std::vector<int>{13, -1}));
  EXPECT_FLOAT_EQ(vrm->springs[0].joints[0].gravityPower, 1.0f);
  EXPECT_FLOAT_EQ(vrm->springs[0].joints[0].stiffness, 0.0f);
  EXPECT_FLOAT_EQ(vrm->springs[0].joints[0].hitRadius, 0.02f);
  ASSERT_EQ(vrm->colliders.size(), 1u);
  EXPECT_FLOAT_EQ(vrm->colliders[0].offset.z(), -0.3f) << "Unity's, as is";
  EXPECT_EQ(vrm->springs[1].colliders, (std::vector<int>{0}));
}

namespace {

PhNode3d *hairNode(PhNode3d &avatar, const std::string &below) {
  return avatar.findByPath("Root/J_Bip_C_Hips/J_Bip_C_Spine/J_Bip_C_Head" +
                           below);
}

Eigen::Vector3f worldAt(const PhNode3d &node) {
  return Eigen::Vector3f(node.getWorldMatrix().toEigen().col(3).head<3>());
}

void step(PhVrmSpringBoneComponent3d &springs, double dt) {
  springs.peelPose();
  springs.sway(dt);
}

} // namespace

// The hair out behind the head falls, stays on its bones' lengths and off
// the collider under it, the branch with it; and reset, it is back.
TEST(PhVrmSpringBoneComponent3d, TheHairFallsAndKeepsOffTheCollider) {
  const fs::path path = writeGlb("PhantomVRMTest-hair.vrm", legacySkeleton());
  PhVrmContainer3dResource container;
  ASSERT_TRUE(container.loadFromFile(PhFilePath::toUtf8(path)));
  PhNode3d world{"World"};
  PhNode3d *avatar = world.addChild(build(container));
  ASSERT_NE(avatar, nullptr);
  auto *springs = avatar->getComponent<PhVrmSpringBoneComponent3d>();
  ASSERT_NE(springs, nullptr);
  world.load();
  PhNode3d *head = hairNode(*avatar, "");
  PhNode3d *mid = hairNode(*avatar, "/J_Sec_Hair1/J_Sec_Hair2");
  PhNode3d *tip = hairNode(*avatar, "/J_Sec_Hair1/J_Sec_Hair2/J_Sec_Hair3");
  PhNode3d *branch = hairNode(*avatar, "/J_Sec_Hair1/J_Sec_Hair2b");
  ASSERT_TRUE(head && mid && tip && branch);
  const Eigen::Vector3f tipAtRest = worldAt(*tip);
  const Eigen::Vector3f branchAtRest = worldAt(*branch);
  const Eigen::Vector3f collider =
      worldAt(*head) + Eigen::Vector3f(0, -0.15f, -0.3f);

  step(*springs, 0.0);
  EXPECT_EQ(springs->getStatus().message, "2 springs, 4 bones, 1 colliders.");
  // Out by the collider's radius and the joint's. Swinging in, it may sink
  // a little for a step or two: VRM puts the tail back on the bone's length
  // after pushing it out, as UniVRM does.
  const float reach = 0.12f;
  float deepest = 0.0f;
  for (int i = 0; i < 300; ++i) {
    step(*springs, 1.0 / 60.0);
    ASSERT_NEAR((worldAt(*tip) - worldAt(*mid)).norm(), 0.15f, 1e-4f)
        << "step " << i;
    deepest = std::max(deepest, reach - (worldAt(*tip) - collider).norm());
  }
  EXPECT_LT(deepest, 0.02f);
  EXPECT_GT((worldAt(*tip) - collider).norm(), reach - 1e-3f)
      << "at rest, off it";
  EXPECT_LT(worldAt(*tip).y(), tipAtRest.y() - 0.05f) << "it fell";
  EXPECT_LT(worldAt(*branch).y(), branchAtRest.y() - 0.02f)
      << "the branch fell too";

  springs->reset();
  step(*springs, 0.0);
  EXPECT_LT((worldAt(*tip) - tipAtRest).norm(), 1e-5f);
  world.unload();
  fs::remove(path);
}

// Stiff and weightless, the hair trails the avatar as it moves off, and is
// back where it rests on it once it stops.
TEST(PhVrmSpringBoneComponent3d, StiffHairTrailsAndComesBack) {
  Json json = legacySkeleton();
  auto &group =
      json["extensions"]["VRM"]["secondaryAnimation"]["boneGroups"][0];
  group["stiffiness"] = 4.0;
  group["gravityPower"] = 0.0;
  group["colliderGroups"] = Json::array();
  const fs::path path = writeGlb("PhantomVRMTest-stiff.vrm", json);
  PhVrmContainer3dResource container;
  ASSERT_TRUE(container.loadFromFile(PhFilePath::toUtf8(path)));
  PhNode3d world{"World"};
  PhNode3d *avatar = world.addChild(build(container));
  auto *springs = avatar->getComponent<PhVrmSpringBoneComponent3d>();
  ASSERT_NE(springs, nullptr);
  world.load();
  PhNode3d *tip = hairNode(*avatar, "/J_Sec_Hair1/J_Sec_Hair2/J_Sec_Hair3");
  ASSERT_NE(tip, nullptr);
  const auto onAvatar = [&] {
    const Eigen::Matrix4f m = avatar->getWorldMatrix().toEigen().inverse() *
                              tip->getWorldMatrix().toEigen();
    return Eigen::Vector3f(m.col(3).head<3>());
  };
  step(*springs, 0.0);
  const Eigen::Vector3f rest = onAvatar();

  avatar->transform().setPosition(PhVector3f(0.3f, 0, 0));
  step(*springs, 1.0 / 60.0);
  EXPECT_LT(onAvatar().x(), rest.x() - 0.05f) << "left behind";
  EXPECT_TRUE(springs->hasLiveContent()) << "swaying: draw again";
  for (int i = 0; i < 600; ++i)
    step(*springs, 1.0 / 60.0);
  EXPECT_LT((onAvatar() - rest).norm(), 1e-3f);
  EXPECT_FALSE(springs->hasLiveContent()) << "at rest: nothing to draw";
  world.unload();
  fs::remove(path);
}

// 0.x's MToon comes as 1.0's: its step from shade to light the same width
// from the same start, its colours linear, its outline in metres, its tiling
// as the base colour texture's transform.
TEST(PhVrmModel, ReadsVrm0sMToonAsVrm1s) {
  const auto vrm = phParseVrm(legacySkeleton().dump());
  ASSERT_TRUE(vrm);
  ASSERT_EQ(vrm->materials.size(), 1u);
  ASSERT_TRUE(vrm->materials[0]);
  const PhVrmMToon &m = *vrm->materials[0];
  EXPECT_EQ(m.alpha, PhVrmMToon::Alpha::Mask);
  EXPECT_FLOAT_EQ(m.alphaCutoff, 0.4f);
  EXPECT_TRUE(m.doubleSided);
  // 0.x: smoothstep(-0.8, -0.7); 1.0: linear from -1 + 0.95 to 1 - 0.95 of
  // the lambert plus 0.75 -- from -0.8 to -0.7 of it.
  EXPECT_FLOAT_EQ(m.shadingToony, 0.95f);
  EXPECT_FLOAT_EQ(m.shadingShift, 0.75f);
  EXPECT_NEAR(m.shadeColor.r, 0.2140f, 1e-4f) << "0.5 decoded";
  EXPECT_FLOAT_EQ(m.giEqualization, 0.9f);
  EXPECT_EQ(m.outlineWidthMode, PhVrmMToon::OutlineWidth::World);
  EXPECT_FLOAT_EQ(m.outlineWidth, 0.0008f) << "0.08 cm";
  EXPECT_FLOAT_EQ(m.outlineColor.r, 1.0f);
  EXPECT_EQ(m.outlineLightingMix, 0.0f) << "a fixed colour";
  EXPECT_FLOAT_EQ(m.uvOffset.x(), 0.1f);
  EXPECT_FLOAT_EQ(m.uvScale.y(), 3.0f);
}

TEST(PhVrmModel, ReadsVrm1sMToon) {
  const Json json = Json::parse(R"({
    "materials": [
      {"name": "Toon", "alphaMode": "BLEND",
       "pbrMetallicRoughness": {
         "baseColorFactor": [0.5, 0.5, 0.5, 1],
         "baseColorTexture": {"index": 0, "extensions": {
           "KHR_texture_transform": {"offset": [0.25, 0], "scale": [2, 2]}}}},
       "extensions": {"VRMC_materials_mtoon": {
         "specVersion": "1.0",
         "shadeColorFactor": [0.1, 0.2, 0.3],
         "shadingToonyFactor": 0.5,
         "matcapTexture": {"index": 2},
         "outlineWidthMode": "screenCoordinates",
         "outlineWidthFactor": 0.01,
         "uvAnimationScrollXSpeedFactor": 0.5}}},
      {"name": "Plain"}
    ],
    "extensions": {"VRMC_vrm": {"specVersion": "1.0"}}
  })");
  const auto vrm = phParseVrm(json.dump());
  ASSERT_TRUE(vrm);
  ASSERT_EQ(vrm->materials.size(), 2u);
  ASSERT_TRUE(vrm->materials[0]);
  EXPECT_FALSE(vrm->materials[1]) << "no MToon: the engine's own";
  const PhVrmMToon &m = *vrm->materials[0];
  EXPECT_EQ(m.alpha, PhVrmMToon::Alpha::Blend);
  EXPECT_FLOAT_EQ(m.baseColor.r, 0.5f) << "linear already";
  EXPECT_EQ(m.baseColorTexture, 0);
  EXPECT_FLOAT_EQ(m.uvOffset.x(), 0.25f);
  EXPECT_FLOAT_EQ(m.uvScale.x(), 2.0f);
  EXPECT_FLOAT_EQ(m.shadeColor.b, 0.3f);
  EXPECT_FLOAT_EQ(m.shadingToony, 0.5f);
  EXPECT_EQ(m.matcapTexture, 2);
  EXPECT_EQ(m.outlineWidthMode, PhVrmMToon::OutlineWidth::Screen);
  EXPECT_FLOAT_EQ(m.outlineWidth, 0.01f);
  EXPECT_FLOAT_EQ(m.uvAnimationScrollX, 0.5f);
}

// The avatar draws with MToon and, by a second material on the same mesh, its
// outline -- a cutout, not blended.
TEST(PhVrmContainer3dResource, DrawsWithMToonAndItsOutline) {
  const fs::path path = writeGlb("PhantomVRMTest-mtoon.vrm", legacySkeleton());
  PhVrmContainer3dResource container;
  ASSERT_TRUE(container.loadFromFile(PhFilePath::toUtf8(path)));
  auto root = build(container);
  ASSERT_NE(root, nullptr);
  auto *renderer =
      root->findByPath("Root/Body")->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(renderer, nullptr);
  const auto materials = renderer->getMaterials();
  ASSERT_EQ(materials.size(), 2u);
  auto *mtoon =
      dynamic_cast<PhVrmMToonMaterial3dResource *>(materials[0].get());
  auto *outline =
      dynamic_cast<PhVrmMToonOutlineMaterial3dResource *>(materials[1].get());
  ASSERT_NE(mtoon, nullptr);
  ASSERT_NE(outline, nullptr);
  EXPECT_EQ(outline->getSurface().get(), mtoon);
  EXPECT_FLOAT_EQ(mtoon->getAlphaCutoff(), 0.4f);
  EXPECT_FALSE(mtoon->isTransparent());
  EXPECT_FALSE(outline->isTransparent());
  EXPECT_TRUE(mtoon->getDoubleSided());
  EXPECT_TRUE(mtoon->hasOutline());
  EXPECT_FLOAT_EQ(mtoon->getParameters().shadingToony, 0.95f);
  // Published, so a saved scene finds both again.
  EXPECT_EQ(container.getMaterial("materials/0").get(), mtoon);
  EXPECT_EQ(container.getMaterial("materials/0/outline").get(), outline);
  fs::remove(path);
}

// Avatars from the user's own assets: set PHANTOM_VRM to a .vrm, or a folder
// of them. Each stands facing the engine's front with every bone it names, a
// second of it follows the first through a retarget, it blinks, and its eyes
// turn to something to its left.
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

    auto *expressions = source->getComponent<PhVrmExpressionsComponent3d>();
    ASSERT_NE(expressions, nullptr);
    EXPECT_GT(vrm->expressions.size(), 10u);
    expressions->setExpressionWeight("blink", 1.0);
    expressions->lateUpdateContent();
    EXPECT_NE(expressions->getStatus().severity, PhSeverity::Error)
        << expressions->getStatus().message;
    size_t moved = 0;
    std::function<void(PhNode3d &)> walk = [&](PhNode3d &node) {
      if (auto *morphs = node.getComponent<PhMorphTargetsComponent3d>()) {
        morphs->morph();
        moved += morphs->getMorphedMesh() ? 1 : 0;
      }
      for (auto *child : node.getChildren())
        walk(*child);
    };
    walk(*source);
    EXPECT_GT(moved, 0u) << "a blink moves a blend shape";

    auto *lookAt = source->getComponent<PhVrmLookAtComponent3d>();
    ASSERT_NE(lookAt, nullptr);
    PhNode3d *thing = world.createChild("Thing");
    thing->transform().setPosition(PhVector3f(
        Eigen::Vector3f(inRoot(*source, Bone::Head) + vrm->forward().toEigen() +
                        vrm->left().toEigen())));
    lookAt->setTarget(PhRef<PhNode3d>(thing));
    lookAt->peelPose();
    lookAt->lateUpdateContent();
    EXPECT_NEAR(lookAt->getYaw(), 45.0, 5.0) << lookAt->getStatus().message;
    if (vrm->lookAt.type == PhVrmLookAt::Type::Bone &&
        figure.nodes[static_cast<size_t>(Bone::LeftEye)]) {
      const PhKinematicPose eye = phPoseInFrameOf(
          *source, *figure.nodes[static_cast<size_t>(Bone::LeftEye)]);
      const Eigen::Vector3f looking =
          (eye.rotation.toEigen() * vrm->forward().toEigen().cast<double>())
              .cast<float>();
      EXPECT_GT(looking.dot(vrm->left().toEigen()), 0.01f) << "it turned";
    }

    // Walked off sideways, its hair and skirt sway and settle, nowhere
    // flying apart.
    auto *springs = source->getComponent<PhVrmSpringBoneComponent3d>();
    ASSERT_EQ(springs != nullptr, !vrm->springs.empty());
    if (!springs)
      continue;
    step(*springs, 0.0);
    bool swayed = false;
    const auto started = std::chrono::steady_clock::now();
    for (int i = 0; i < 240; ++i) {
      if (i < 30)
        source->transform().setPosition(PhVector3f(0.01f * (i + 1), 0, 0));
      step(*springs, 1.0 / 60.0);
      swayed = swayed || springs->hasLiveContent();
    }
    const double perStep = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - started)
                               .count() /
                           240.0;
    EXPECT_TRUE(swayed);
    EXPECT_EQ(springs->getStatus().severity, PhSeverity::Ok)
        << springs->getStatus().message;
    std::function<void(PhNode3d &)> finite = [&](PhNode3d &node) {
      ASSERT_TRUE(node.getWorldMatrix().toEigen().allFinite())
          << node.getName();
      for (auto *child : node.getChildren())
        finite(*child);
    };
    finite(*source);
    RecordProperty(vrm->meta.name + " ms per step", std::to_string(perStep));
    std::cout << vrm->meta.name << ": " << springs->getStatus().message << " "
              << perStep << " ms a step\n";
  }
}
