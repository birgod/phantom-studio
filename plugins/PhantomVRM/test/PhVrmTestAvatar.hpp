#pragma once

// A VRM 0.x avatar made in the test, for the plugin's tests: nothing of a
// user's (whose models may not be redistributed) in the repository.

#include <core/PhBase64.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include "PhVrmContainer3dResource.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace phVrmTest {

using Json = nlohmann::json;
namespace fs = std::filesystem;

// A glTF binary of `json` alone, its buffers in it as data URIs.
inline fs::path writeGlb(const std::string &name, const Json &json) {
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
inline Json legacySkeleton() {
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
  return {{"asset", {{"version", "2.0"}}},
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
                   {"binds", {{{"mesh", 0}, {"index", 0}, {"weight", 50}}}}},
                  // Reddens the skin and slides its texture across: a
                  // material's colour and tiling, Unity's.
                  {{"name", "Blush"},
                   {"presetName", "unknown"},
                   {"materialValues",
                    {{{"materialName", "Skin"},
                      {"propertyName", "_Color"},
                      {"targetValue", {1, 0.5, 0.5, 1}}},
                     {{"materialName", "Skin"},
                      {"propertyName", "_MainTex_ST_S"},
                      {"targetValue", {4, 1, 0.5, 0}}},
                     {{"materialName", "Nowhere"},
                      {"propertyName", "_Color"},
                      {"targetValue", {0, 0, 0, 1}}}}}}}}}},
              {"materialProperties",
               {{{"name", "Skin"},
                 {"shader", "VRM/MToon"},
                 {"renderQueue", 3500},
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

inline std::unique_ptr<PhNode3d>
build(const PhVrmContainer3dResource &container) {
  return std::unique_ptr<PhNode3d>(
      PhScene3dArchive::instantiateContainer(container));
}

} // namespace phVrmTest
