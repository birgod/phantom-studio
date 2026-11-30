#pragma once

#include <kinematics/PhHumanoid.hpp>
#include <math/PhVector.hpp>

#include <array>
#include <cstdint>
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

// How an expression treats the blink, look-at or mouth expressions while it
// shows: leaves them, holds them at 0, or fades them as it grows.
enum class PhVrmOverride : uint8_t { None, Block, Blend };

// A face the avatar can make: a preset ("happy", "aa", "blink") or one of its
// own, by name.
struct PhVrmExpression {
  std::string name;
  bool preset = false;
  // A blend shape it moves: of the mesh the glTF node draws, the target at
  // `index`, as far as `weight` (0..1) when the expression is at 1.
  struct MorphBind {
    int node = -1;
    int index = -1;
    float weight = 1.0f;
  };
  std::vector<MorphBind> morphs;
  // Above 0.5 is all of it, else none.
  bool binary = false;
  PhVrmOverride overrideBlink = PhVrmOverride::None;
  PhVrmOverride overrideLookAt = PhVrmOverride::None;
  PhVrmOverride overrideMouth = PhVrmOverride::None;
  // Material colour and texture transform binds, which nothing applies yet.
  size_t materialBinds = 0;
};

// How far the eyes, or the look expressions, follow a gaze: up to `inputMax`
// degrees off ahead, linearly up to `outputScale` (degrees of eye turn, or an
// expression's weight).
struct PhVrmRangeMap {
  float inputMax = 90.0f;
  float outputScale = 10.0f;
};

struct PhVrmLookAt {
  enum class Type : uint8_t { Bone, Expression };
  Type type = Type::Bone;
  // Between the eyes, in the head's frame (the engine's axes).
  PhVector3f offset = PhVector3f::Zero();
  PhVrmRangeMap horizontalInner;
  PhVrmRangeMap horizontalOuter;
  PhVrmRangeMap verticalDown;
  PhVrmRangeMap verticalUp;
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
  std::vector<PhVrmExpression> expressions;
  PhVrmLookAt lookAt;

  PhVrmModel() { bones.fill(-1); }

  // Where the avatar faces and where its left is, in the frame of the model's
  // root (the engine's axes): 0.x faces glTF's -z, which the depth mirror
  // turns to +z; 1.0 faces glTF's +z, so -z.
  PhVector3f forward() const;
  PhVector3f left() const;
  // The expression of that name (exactly), or null.
  const PhVrmExpression *findExpression(std::string_view name) const;
};

// VRM 1.0's name for a VRM 0.x preset ("a" -> "aa", "joy" -> "happy", as
// 0.x writes them); empty for none.
std::string phVrmPresetOf0(std::string_view preset);

// The VRM part of a glTF binary's JSON chunk; nothing when the JSON carries no
// VRM extension or does not parse.
std::optional<PhVrmModel> phParseVrm(std::string_view json);
// The VRM in a glTF binary file (.vrm); nothing when it is not one.
std::optional<PhVrmModel> phReadVrm(const std::string &path);
