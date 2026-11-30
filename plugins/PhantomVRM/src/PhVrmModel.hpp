#pragma once

#include <kinematics/PhHumanoid.hpp>

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Who made the avatar and on what terms.
struct PhVrmMeta {
  std::string name;
  std::string version;
  std::vector<std::string> authors;
  std::string contactInformation;
  std::vector<std::string> references;
  // The terms of use in the file's own words ("commercialUssageName" ->
  // "Allow"). 0.x's terms do not map one to one onto 1.0's -- one licence
  // name spans several of them -- so they are shown as written: terms shown
  // wrongly would mislead whoever decides whether they may use the avatar.
  std::map<std::string, std::string> terms;
};

// What a VRM says beyond its glTF, in VRM 1.0's terms whichever version wrote
// it: a 0.x file is read into the same form, so nothing past the reading needs
// to know which it was.
struct PhVrmModel {
  std::string specVersion; // "0.0", "1.0", as the file says
  bool legacy = false;     // VRM 0.x
  PhVrmMeta meta;
  // Each bone's glTF node index (Ph3dDecodeNode::source); -1 where the
  // avatar has none.
  std::array<int, kPhHumanoidBoneCount> bones;

  PhVrmModel() { bones.fill(-1); }
};

// The VRM part of a glTF binary's JSON chunk; nothing when the JSON carries no
// VRM extension or does not parse.
std::optional<PhVrmModel> phParseVrm(std::string_view json);
// The VRM in a glTF binary file (.vrm); nothing when it is not one.
std::optional<PhVrmModel> phReadVrm(const std::string &path);
