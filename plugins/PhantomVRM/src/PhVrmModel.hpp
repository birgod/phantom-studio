#pragma once

#include <core/PhColor.hpp>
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
  // A colour of a material it changes: of the glTF material at `material`,
  // towards `value` (linear) when the expression is at 1.
  enum class ColorTarget : uint8_t {
    Color,
    EmissionColor,
    ShadeColor,
    MatcapColor,
    RimColor,
    OutlineColor
  };
  struct ColorBind {
    int material = -1;
    ColorTarget target = ColorTarget::Color;
    PhColor value;
  };
  std::vector<ColorBind> colors;
  // Where a material reads its textures, towards this scale and offset (glTF's
  // UVs) when the expression is at 1. VRM 0.x may move one axis alone.
  struct TextureTransformBind {
    int material = -1;
    PhVector2f scale = PhVector2f(1.0f, 1.0f);
    PhVector2f offset = PhVector2f::Zero();
    bool u = true;
    bool v = true;
  };
  std::vector<TextureTransformBind> textureTransforms;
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

// A shape spring bones keep out of, on a glTF node, in its frame (the
// engine's axes).
struct PhVrmCollider {
  enum class Shape : uint8_t { Sphere, Capsule };
  int node = -1;
  Shape shape = Shape::Sphere;
  PhVector3f offset = PhVector3f::Zero();
  float radius = 0.0f;
  PhVector3f tail = PhVector3f::Zero(); // a capsule's other end
};

// A bone of a spring chain. Each joint turns towards the next one, as its
// own settings say; the last only marks where the one before ends.
struct PhVrmSpringJoint {
  int node = -1; // -1: VRM 0.x's end, 7 cm on from the joint before
  float hitRadius = 0.0f;
  float stiffness = 1.0f;
  float gravityPower = 0.0f;
  PhVector3f gravityDir = PhVector3f(0, -1, 0);
  float dragForce = 0.5f;
};

// A chain that sways (hair, a skirt, a tail), from its root down, kept out of
// `colliders` (indices into PhVrmModel::colliders). Its inertia is felt as
// `center` moves (a glTF node), or the world when -1.
struct PhVrmSpring {
  std::string name;
  std::vector<PhVrmSpringJoint> joints;
  std::vector<int> colliders;
  int center = -1;
};

// A material drawn as VRM's toon shader, MToon, in VRM 1.0's terms: lit
// towards the base colour, shaded towards the shade colour, the step between
// as sharp as `shadingToony`; a rim, a matcap, and an outline. Colours are
// linear. Textures are glTF texture indices, -1 for none.
struct PhVrmMToon {
  enum class Alpha : uint8_t { Opaque, Mask, Blend };
  enum class OutlineWidth : uint8_t { None, World, Screen };

  PhColor baseColor{1.0f, 1.0f, 1.0f, 1.0f};
  int baseColorTexture = -1;
  Alpha alpha = Alpha::Opaque;
  float alphaCutoff = 0.5f;
  bool doubleSided = false;
  bool transparentWithZWrite = false;
  // Where a blended one draws among the others (1.0's renderQueueOffsetNumber,
  // 0.x's render queue past Unity's transparent one): lower first.
  int renderQueueOffset = 0;
  int normalTexture = -1;
  float normalScale = 1.0f;
  PhColor emissive{0.0f, 0.0f, 0.0f, 1.0f};
  int emissiveTexture = -1;

  PhColor shadeColor{0.0f, 0.0f, 0.0f, 1.0f};
  int shadeMultiplyTexture = -1;
  float shadingShift = 0.0f;
  int shadingShiftTexture = -1;
  float shadingShiftTextureScale = 1.0f;
  float shadingToony = 0.9f;
  float giEqualization = 0.9f;

  PhColor matcapColor{1.0f, 1.0f, 1.0f, 1.0f};
  int matcapTexture = -1;
  PhColor rimColor{0.0f, 0.0f, 0.0f, 1.0f};
  float rimFresnelPower = 5.0f;
  float rimLift = 0.0f;
  int rimMultiplyTexture = -1;
  float rimLightingMix = 1.0f;

  OutlineWidth outlineWidthMode = OutlineWidth::None;
  float outlineWidth = 0.0f; // metres, or of the screen's height
  int outlineWidthMultiplyTexture = -1;
  PhColor outlineColor{0.0f, 0.0f, 0.0f, 1.0f};
  float outlineLightingMix = 1.0f;

  int uvAnimationMaskTexture = -1;
  float uvAnimationScrollX = 0.0f; // UVs a second
  float uvAnimationScrollY = 0.0f;
  float uvAnimationRotation = 0.0f; // turns a second
  // Where every texture is read: the base colour texture's transform.
  PhVector2f uvOffset = PhVector2f::Zero();
  PhVector2f uvScale = PhVector2f(1.0f, 1.0f);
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
  std::vector<PhVrmCollider> colliders;
  // In the order they move: a chain hanging from another's joint comes after
  // it.
  std::vector<PhVrmSpring> springs;
  // By glTF material index; none for a material MToon does not draw.
  std::vector<std::optional<PhVrmMToon>> materials;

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
