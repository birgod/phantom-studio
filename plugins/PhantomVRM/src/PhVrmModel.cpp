#include "PhVrmModel.hpp"

#include <os/PhFilePath.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>

#include <nlohmann/json.hpp>

namespace {

using Json = nlohmann::json;

const Json *member(const Json &object, const char *key) {
  if (!object.is_object())
    return nullptr;
  const auto it = object.find(key);
  return it == object.end() ? nullptr : &*it;
}

std::string text(const Json &object, const char *key) {
  const Json *value = member(object, key);
  return value && value->is_string() ? value->get<std::string>()
                                     : std::string{};
}

std::vector<std::string> texts(const Json &object, const char *key) {
  std::vector<std::string> out;
  if (const Json *value = member(object, key); value && value->is_array())
    for (const Json &entry : *value)
      if (entry.is_string() && !entry.get<std::string>().empty())
        out.push_back(entry.get<std::string>());
  return out;
}

float number(const Json &object, const char *key, float fallback) {
  const Json *value = member(object, key);
  return value && value->is_number() ? value->get<float>() : fallback;
}

bool flag(const Json &object, const char *key) {
  const Json *value = member(object, key);
  return value && value->is_boolean() && value->get<bool>();
}

int index(const Json &object, const char *key) {
  const Json *value = member(object, key);
  return value && value->is_number_integer() ? value->get<int>() : -1;
}

// An array member, or an empty one.
const Json &list(const Json &object, const char *key) {
  static const Json none = Json::array();
  const Json *value = member(object, key);
  return value && value->is_array() ? *value : none;
}

float linearOf(float srgb) {
  return srgb <= 0.04045f ? srgb / 12.92f
                          : std::pow((srgb + 0.055f) / 1.055f, 2.4f);
}

// A glTF colour factor, linear already: rgb or rgba.
PhColor colorOf(const Json &object, const char *key, PhColor fallback) {
  const Json &v = list(object, key);
  if (v.size() < 3 || !v[0].is_number() || !v[1].is_number() ||
      !v[2].is_number())
    return fallback;
  return PhColor(v[0].get<float>(), v[1].get<float>(), v[2].get<float>(),
                 v.size() > 3 && v[3].is_number() ? v[3].get<float>() : 1.0f);
}

// Unity's UVs run up the texture, glTF's down: a tiling's offset, moved
// over to glTF's.
float gltfOffsetV(float scaleV, float offsetV) {
  return 1.0f - scaleV - offsetV;
}

// Only those the file gives, strings and flags alike.
void readTerms(const Json &meta, std::initializer_list<const char *> keys,
               PhVrmMeta &out) {
  for (const char *key : keys) {
    const Json *value = member(meta, key);
    if (!value)
      continue;
    if (value->is_boolean())
      out.terms[key] = value->get<bool>() ? "true" : "false";
    else if (value->is_string() && !value->get<std::string>().empty())
      out.terms[key] = value->get<std::string>();
  }
}

void setBone(PhVrmModel &out, std::optional<PhHumanoidBone> bone,
             const Json &node, size_t nodeCount) {
  if (!bone || !node.is_number_integer())
    return;
  const auto at = node.get<int64_t>();
  if (at >= 0 && static_cast<size_t>(at) < nodeCount)
    out.bones[static_cast<size_t>(*bone)] = static_cast<int>(at);
}

PhVrmOverride overrideOf(const Json &expression, const char *key) {
  const std::string mode = text(expression, key);
  return mode == "block"   ? PhVrmOverride::Block
         : mode == "blend" ? PhVrmOverride::Blend
                           : PhVrmOverride::None;
}

PhVrmExpression readExpression1(const std::string &name, bool preset,
                                const Json &source, size_t nodeCount,
                                size_t materialCount) {
  PhVrmExpression out;
  out.name = name;
  out.preset = preset;
  for (const Json &bind : list(source, "morphTargetBinds")) {
    const int node = index(bind, "node");
    const int target = index(bind, "index");
    if (node >= 0 && static_cast<size_t>(node) < nodeCount && target >= 0)
      out.morphs.push_back({node, target, number(bind, "weight", 1.0f)});
  }
  for (const Json &bind : list(source, "materialColorBinds")) {
    const std::string type = text(bind, "type");
    using Target = PhVrmExpression::ColorTarget;
    const std::optional<Target> target =
        type == "color"           ? Target::Color
        : type == "emissionColor" ? Target::EmissionColor
        : type == "shadeColor"    ? Target::ShadeColor
        : type == "matcapColor"   ? Target::MatcapColor
        : type == "rimColor"      ? Target::RimColor
        : type == "outlineColor"  ? Target::OutlineColor
                                  : std::optional<Target>();
    const int material = index(bind, "material");
    if (target && material >= 0 &&
        static_cast<size_t>(material) < materialCount)
      out.colors.push_back(
          {material, *target, colorOf(bind, "targetValue", PhColor())});
  }
  for (const Json &bind : list(source, "textureTransformBinds")) {
    const int material = index(bind, "material");
    if (material < 0 || static_cast<size_t>(material) >= materialCount)
      continue;
    PhVrmExpression::TextureTransformBind transform;
    transform.material = material;
    if (const Json &scale = list(bind, "scale");
        scale.size() == 2 && scale[0].is_number() && scale[1].is_number())
      transform.scale =
          PhVector2f(scale[0].get<float>(), scale[1].get<float>());
    if (const Json &offset = list(bind, "offset");
        offset.size() == 2 && offset[0].is_number() && offset[1].is_number())
      transform.offset =
          PhVector2f(offset[0].get<float>(), offset[1].get<float>());
    out.textureTransforms.push_back(transform);
  }
  out.binary = flag(source, "isBinary");
  out.overrideBlink = overrideOf(source, "overrideBlink");
  out.overrideLookAt = overrideOf(source, "overrideLookAt");
  out.overrideMouth = overrideOf(source, "overrideMouth");
  return out;
}

PhVrmRangeMap rangeOf(const Json *source, float outputScale) {
  PhVrmRangeMap out;
  out.outputScale = outputScale;
  if (!source)
    return out;
  out.inputMax = number(*source, "inputMaxValue", out.inputMax);
  out.outputScale = number(*source, "outputScale", out.outputScale);
  return out;
}

void readVrm1(const Json &vrm, size_t nodeCount, size_t materialCount,
              PhVrmModel &out) {
  if (const Json *meta = member(vrm, "meta")) {
    out.meta.name = text(*meta, "name");
    out.meta.version = text(*meta, "version");
    out.meta.authors = texts(*meta, "authors");
    out.meta.contactInformation = text(*meta, "contactInformation");
    out.meta.references = texts(*meta, "references");
    readTerms(*meta,
              {"avatarPermission", "allowExcessivelyViolentUsage",
               "allowExcessivelySexualUsage", "commercialUsage",
               "allowPoliticalOrReligiousUsage", "allowAntisocialOrHateUsage",
               "creditNotation", "allowRedistribution", "modification",
               "licenseUrl", "otherLicenseUrl", "copyrightInformation",
               "thirdPartyLicenses"},
              out.meta);
  }
  if (const Json *humanoid = member(vrm, "humanoid"))
    if (const Json *bones = member(*humanoid, "humanBones");
        bones && bones->is_object())
      for (const auto &[name, bone] : bones->items())
        if (const Json *node = member(bone, "node"))
          setBone(out, phHumanoidBoneFromName(name), *node, nodeCount);

  if (const Json *expressions = member(vrm, "expressions"))
    for (const auto &[group, preset] :
         {std::pair{"preset", true}, std::pair{"custom", false}})
      if (const Json *named = member(*expressions, group);
          named && named->is_object())
        for (const auto &[name, expression] : named->items())
          if (!out.findExpression(name))
            out.expressions.push_back(readExpression1(
                name, preset, expression, nodeCount, materialCount));

  if (const Json *lookAt = member(vrm, "lookAt")) {
    PhVrmLookAt &look = out.lookAt;
    look.type = text(*lookAt, "type") == "expression"
                    ? PhVrmLookAt::Type::Expression
                    : PhVrmLookAt::Type::Bone;
    if (const Json &offset = list(*lookAt, "offsetFromHeadBone");
        offset.size() == 3 && offset[0].is_number())
      // glTF's right-handed axes, mirrored through depth as the model is.
      look.offset = PhVector3f(offset[0].get<float>(), offset[1].get<float>(),
                               -offset[2].get<float>());
    const float scale = look.type == PhVrmLookAt::Type::Bone ? 10.0f : 1.0f;
    look.horizontalInner =
        rangeOf(member(*lookAt, "rangeMapHorizontalInner"), scale);
    look.horizontalOuter =
        rangeOf(member(*lookAt, "rangeMapHorizontalOuter"), scale);
    look.verticalDown = rangeOf(member(*lookAt, "rangeMapVerticalDown"), scale);
    look.verticalUp = rangeOf(member(*lookAt, "rangeMapVerticalUp"), scale);
  }
}

// glTF's right-handed axes, mirrored through depth as the model is.
PhVector3f mirrored(const Json &object, const char *key, PhVector3f fallback) {
  const Json &v = list(object, key);
  if (v.size() != 3 || !v[0].is_number() || !v[1].is_number() ||
      !v[2].is_number())
    return fallback;
  return PhVector3f(v[0].get<float>(), v[1].get<float>(), -v[2].get<float>());
}

bool validNode(int node, size_t nodeCount) {
  return node >= 0 && static_cast<size_t>(node) < nodeCount;
}

void readSpringBone1(const Json &springBone, size_t nodeCount,
                     PhVrmModel &out) {
  // Indices of the file's colliders among those kept.
  std::vector<int> kept;
  for (const Json &source : list(springBone, "colliders")) {
    PhVrmCollider collider;
    collider.node = index(source, "node");
    const Json *shape = member(source, "shape");
    const Json *sphere = shape ? member(*shape, "sphere") : nullptr;
    const Json *capsule = shape ? member(*shape, "capsule") : nullptr;
    if (!validNode(collider.node, nodeCount) || !(sphere || capsule)) {
      kept.push_back(-1);
      continue;
    }
    const Json &body = sphere ? *sphere : *capsule;
    collider.shape =
        sphere ? PhVrmCollider::Shape::Sphere : PhVrmCollider::Shape::Capsule;
    collider.offset = mirrored(body, "offset", PhVector3f::Zero());
    collider.radius = number(body, "radius", 0.0f);
    collider.tail = mirrored(body, "tail", PhVector3f::Zero());
    kept.push_back(static_cast<int>(out.colliders.size()));
    out.colliders.push_back(collider);
  }
  std::vector<std::vector<int>> groups;
  for (const Json &group : list(springBone, "colliderGroups")) {
    std::vector<int> members;
    for (const Json &c : list(group, "colliders"))
      if (c.is_number_integer() && c.get<size_t>() < kept.size() &&
          kept[c.get<size_t>()] >= 0)
        members.push_back(kept[c.get<size_t>()]);
    groups.push_back(std::move(members));
  }
  for (const Json &source : list(springBone, "springs")) {
    PhVrmSpring spring;
    spring.name = text(source, "name");
    spring.center = index(source, "center");
    if (!validNode(spring.center, nodeCount))
      spring.center = -1;
    for (const Json &joint : list(source, "joints")) {
      PhVrmSpringJoint j;
      j.node = index(joint, "node");
      if (!validNode(j.node, nodeCount))
        continue;
      j.hitRadius = number(joint, "hitRadius", 0.0f);
      j.stiffness = number(joint, "stiffness", 1.0f);
      j.gravityPower = number(joint, "gravityPower", 0.0f);
      j.gravityDir = mirrored(joint, "gravityDir", PhVector3f(0, -1, 0));
      j.dragForce = number(joint, "dragForce", 0.5f);
      spring.joints.push_back(j);
    }
    for (const Json &g : list(source, "colliderGroups"))
      if (g.is_number_integer() && g.get<size_t>() < groups.size())
        for (int c : groups[g.get<size_t>()])
          if (std::ranges::find(spring.colliders, c) == spring.colliders.end())
            spring.colliders.push_back(c);
    // A chain of one joint has nothing to turn towards.
    if (spring.joints.size() >= 2)
      out.springs.push_back(std::move(spring));
  }
}

} // namespace

std::string phVrmPresetOf0(std::string_view preset) {
  static const std::pair<std::string_view, std::string_view> kNames[] = {
      {"neutral", "neutral"},
      {"a", "aa"},
      {"i", "ih"},
      {"u", "ou"},
      {"e", "ee"},
      {"o", "oh"},
      {"blink", "blink"},
      {"blink_l", "blinkLeft"},
      {"blink_r", "blinkRight"},
      {"joy", "happy"},
      {"angry", "angry"},
      {"sorrow", "sad"},
      {"fun", "relaxed"},
      {"lookup", "lookUp"},
      {"lookdown", "lookDown"},
      {"lookleft", "lookLeft"},
      {"lookright", "lookRight"}};
  for (const auto &[from, to] : kNames)
    if (from == preset)
      return std::string(to);
  return {};
}

namespace {

// Unity's axes, which are the engine's (three-vrm turns z over for glTF's).
PhVector3f unityVector(const Json *v, PhVector3f fallback) {
  if (!v)
    return fallback;
  return PhVector3f(number(*v, "x", fallback.x()),
                    number(*v, "y", fallback.y()),
                    number(*v, "z", fallback.z()));
}

// 0.x sways every bone under a group's roots, each towards its first child --
// a leaf towards a point 7 cm on -- and with the group's settings. As 1.0's
// chains: down the first children, each further child starting a chain of
// its own after the one it hangs from.
void readSecondary0(const Json &secondary, const Json &nodes, PhVrmModel &out) {
  const size_t nodeCount = nodes.size();
  std::vector<std::vector<int>> groups;
  for (const Json &group : list(secondary, "colliderGroups")) {
    std::vector<int> members;
    const int node = index(group, "node");
    for (const Json &sphere : list(group, "colliders")) {
      if (!validNode(node, nodeCount))
        break;
      PhVrmCollider collider;
      collider.node = node;
      collider.offset =
          unityVector(member(sphere, "offset"), PhVector3f::Zero());
      collider.radius = number(sphere, "radius", 0.0f);
      members.push_back(static_cast<int>(out.colliders.size()));
      out.colliders.push_back(collider);
    }
    groups.push_back(std::move(members));
  }
  const auto childrenOf = [&](int node) {
    std::vector<int> children;
    for (const Json &c : list(nodes[static_cast<size_t>(node)], "children"))
      if (c.is_number_integer() && validNode(c.get<int>(), nodeCount))
        children.push_back(c.get<int>());
    return children;
  };
  // A bone sways in one chain only, the first that reaches it: groups may
  // name a root under another's.
  std::vector<bool> taken(nodeCount, false);
  for (const Json &group : list(secondary, "boneGroups")) {
    PhVrmSpringJoint settings;
    settings.hitRadius = number(group, "hitRadius", 0.02f);
    settings.stiffness = number(group, "stiffiness", 1.0f); // sic
    settings.gravityPower = number(group, "gravityPower", 0.0f);
    settings.gravityDir =
        unityVector(member(group, "gravityDir"), PhVector3f(0, -1, 0));
    settings.dragForce = number(group, "dragForce", 0.4f);
    PhVrmSpring base;
    base.name = text(group, "comment");
    base.center = index(group, "center");
    if (!validNode(base.center, nodeCount))
      base.center = -1;
    for (const Json &g : list(group, "colliderGroups"))
      if (g.is_number_integer() && g.get<size_t>() < groups.size())
        for (int c : groups[g.get<size_t>()])
          if (std::ranges::find(base.colliders, c) == base.colliders.end())
            base.colliders.push_back(c);
    const std::function<void(int)> chainFrom = [&](int start) {
      PhVrmSpring spring = base;
      std::vector<int> branches;
      for (int node = start; node >= 0 && !taken[static_cast<size_t>(node)];) {
        taken[static_cast<size_t>(node)] = true;
        PhVrmSpringJoint joint = settings;
        joint.node = node;
        spring.joints.push_back(joint);
        const std::vector<int> children = childrenOf(node);
        branches.insert(branches.end(),
                        children.begin() + (children.empty() ? 0 : 1),
                        children.end());
        node = children.empty() ? -1 : children.front();
      }
      if (spring.joints.empty())
        return;
      PhVrmSpringJoint end = settings;
      end.node = -1;
      spring.joints.push_back(end);
      out.springs.push_back(std::move(spring));
      for (int branch : branches)
        chainFrom(branch);
    };
    for (const Json &bone : list(group, "bones"))
      if (bone.is_number_integer() && validNode(bone.get<int>(), nodeCount))
        chainFrom(bone.get<int>());
  }
}

// A 0.x material value as 1.0's bind, as UniVRM migrates it: Unity's
// properties by name, its colours display-encoded, its tilings ("_MainTex_ST":
// scale, then offset) with V running up.
void readMaterialValue0(const Json &value, const Json &materials,
                        PhVrmExpression &out) {
  const std::string name = text(value, "materialName");
  const std::string property = text(value, "propertyName");
  const Json &target = list(value, "targetValue");
  if (target.size() < 4 ||
      !std::ranges::all_of(target, [](const Json &v) { return v.is_number(); }))
    return;
  const auto at = [&](size_t i) { return target[i].get<float>(); };
  using Target = PhVrmExpression::ColorTarget;
  const std::optional<Target> color =
      property == "_Color"           ? Target::Color
      : property == "_EmissionColor" ? Target::EmissionColor
      : property == "_ShadeColor"    ? Target::ShadeColor
      : property == "_RimColor"      ? Target::RimColor
      : property == "_OutlineColor"  ? Target::OutlineColor
                                     : std::optional<Target>();
  const bool tiling = property == "_MainTex_ST" ||
                      property == "_MainTex_ST_S" ||
                      property == "_MainTex_ST_T";
  for (size_t m = 0; m < materials.size(); ++m) {
    if (text(materials[m], "name") != name)
      continue;
    const int material = static_cast<int>(m);
    if (color)
      out.colors.push_back(
          {material, *color,
           PhColor(linearOf(at(0)), linearOf(at(1)), linearOf(at(2)), at(3))});
    else if (tiling)
      out.textureTransforms.push_back(
          {material, PhVector2f(at(0), at(1)),
           PhVector2f(at(2), gltfOffsetV(at(1), at(3))),
           property != "_MainTex_ST_T", property != "_MainTex_ST_S"});
  }
}

void readVrm0(const Json &vrm, const Json &nodes, const Json &materials,
              PhVrmModel &out) {
  const size_t nodeCount = nodes.size();
  if (const Json *meta = member(vrm, "meta")) {
    out.meta.name = text(*meta, "title");
    out.meta.version = text(*meta, "version");
    if (std::string author = text(*meta, "author"); !author.empty())
      out.meta.authors.push_back(std::move(author));
    out.meta.contactInformation = text(*meta, "contactInformation");
    if (std::string reference = text(*meta, "reference"); !reference.empty())
      out.meta.references.push_back(std::move(reference));
    readTerms(*meta,
              {"allowedUserName", "violentUssageName", "sexualUssageName",
               "commercialUssageName", "otherPermissionUrl", "licenseName",
               "otherLicenseUrl"},
              out.meta);
  }
  // Unity's bone names, whose thumb is one bone out from 1.0's.
  if (const Json *humanoid = member(vrm, "humanoid"))
    if (const Json *bones = member(*humanoid, "humanBones");
        bones && bones->is_array())
      for (const Json &bone : *bones)
        if (const Json *node = member(bone, "node"))
          setBone(out, phHumanoidBoneFromUnityName(text(bone, "bone")), *node,
                  nodeCount);

  // A bind names a mesh, which 1.0 names by the nodes that draw it.
  std::vector<std::vector<int>> drawnBy;
  for (size_t n = 0; n < nodes.size(); ++n)
    if (const int mesh = index(nodes[n], "mesh"); mesh >= 0) {
      if (drawnBy.size() <= static_cast<size_t>(mesh))
        drawnBy.resize(static_cast<size_t>(mesh) + 1);
      drawnBy[static_cast<size_t>(mesh)].push_back(static_cast<int>(n));
    }
  if (const Json *master = member(vrm, "blendShapeMaster"))
    for (const Json &group : list(*master, "blendShapeGroups")) {
      PhVrmExpression expression;
      expression.name = phVrmPresetOf0(text(group, "presetName"));
      expression.preset = !expression.name.empty();
      if (!expression.preset)
        expression.name = text(group, "name");
      if (expression.name.empty() || out.findExpression(expression.name))
        continue;
      for (const Json &bind : list(group, "binds")) {
        const int mesh = index(bind, "mesh");
        const int target = index(bind, "index");
        if (mesh < 0 || static_cast<size_t>(mesh) >= drawnBy.size() ||
            target < 0)
          continue;
        // 0.x weighs a bind out of 100.
        const float weight = number(bind, "weight", 100.0f) / 100.0f;
        for (int node : drawnBy[static_cast<size_t>(mesh)])
          expression.morphs.push_back({node, target, weight});
      }
      for (const Json &value : list(group, "materialValues"))
        readMaterialValue0(value, materials, expression);
      expression.binary = flag(group, "isBinary");
      out.expressions.push_back(std::move(expression));
    }

  // 0.x's look-at curves are taken as the straight lines 1.0 has, from 0 to
  // their range, as UniVRM migrates them. The offset is in Unity's axes,
  // which are the engine's (three-vrm turns its z over for glTF's).
  if (const Json *firstPerson = member(vrm, "firstPerson")) {
    PhVrmLookAt &look = out.lookAt;
    look.type = text(*firstPerson, "lookAtTypeName") == "BlendShape"
                    ? PhVrmLookAt::Type::Expression
                    : PhVrmLookAt::Type::Bone;
    if (const Json *offset = member(*firstPerson, "firstPersonBoneOffset"))
      look.offset =
          PhVector3f(number(*offset, "x", 0.0f), number(*offset, "y", 0.0f),
                     number(*offset, "z", 0.0f));
    const float scale = look.type == PhVrmLookAt::Type::Bone ? 10.0f : 1.0f;
    const auto range = [&](const char *key) {
      PhVrmRangeMap map;
      map.outputScale = scale;
      if (const Json *curve = member(*firstPerson, key)) {
        map.inputMax = number(*curve, "xRange", map.inputMax);
        map.outputScale = number(*curve, "yRange", map.outputScale);
      }
      return map;
    };
    look.horizontalInner = range("lookAtHorizontalInner");
    look.horizontalOuter = range("lookAtHorizontalOuter");
    look.verticalDown = range("lookAtVerticalDown");
    look.verticalUp = range("lookAtVerticalUp");
  }

  if (const Json *secondary = member(vrm, "secondaryAnimation"))
    readSecondary0(*secondary, nodes, out);
}

// MToon, as glTF's core material and VRM's own parameters say it.

// A texture info's texture ({"index": n}).
int textureOf(const Json &object, const char *key) {
  const Json *info = member(object, key);
  return info ? index(*info, "index") : -1;
}

void readCoreMaterial(const Json &material, PhVrmMToon &out) {
  if (const Json *pbr = member(material, "pbrMetallicRoughness")) {
    out.baseColor = colorOf(*pbr, "baseColorFactor", out.baseColor);
    out.baseColorTexture = textureOf(*pbr, "baseColorTexture");
    if (const Json *texture = member(*pbr, "baseColorTexture"))
      if (const Json *extensions = member(*texture, "extensions"))
        if (const Json *transform =
                member(*extensions, "KHR_texture_transform")) {
          const Json &offset = list(*transform, "offset");
          const Json &scale = list(*transform, "scale");
          if (offset.size() == 2 && offset[0].is_number())
            out.uvOffset =
                PhVector2f(offset[0].get<float>(), offset[1].get<float>());
          if (scale.size() == 2 && scale[0].is_number())
            out.uvScale =
                PhVector2f(scale[0].get<float>(), scale[1].get<float>());
        }
  }
  const std::string alpha = text(material, "alphaMode");
  out.alpha = alpha == "MASK"    ? PhVrmMToon::Alpha::Mask
              : alpha == "BLEND" ? PhVrmMToon::Alpha::Blend
                                 : PhVrmMToon::Alpha::Opaque;
  out.alphaCutoff = number(material, "alphaCutoff", 0.5f);
  out.doubleSided = flag(material, "doubleSided");
  out.normalTexture = textureOf(material, "normalTexture");
  if (const Json *normal = member(material, "normalTexture"))
    out.normalScale = number(*normal, "scale", 1.0f);
  out.emissive = colorOf(material, "emissiveFactor", out.emissive);
  if (const Json *extensions = member(material, "extensions"))
    if (const Json *strength =
            member(*extensions, "KHR_materials_emissive_strength")) {
      const float k = number(*strength, "emissiveStrength", 1.0f);
      out.emissive = PhColor(out.emissive.r * k, out.emissive.g * k,
                             out.emissive.b * k, 1.0f);
    }
  out.emissiveTexture = textureOf(material, "emissiveTexture");
}

void readMToon1(const Json &mtoon, PhVrmMToon &out) {
  out.transparentWithZWrite = flag(mtoon, "transparentWithZWrite");
  out.renderQueueOffset =
      static_cast<int>(number(mtoon, "renderQueueOffsetNumber", 0.0f));
  out.shadeColor = colorOf(mtoon, "shadeColorFactor", out.shadeColor);
  out.shadeMultiplyTexture = textureOf(mtoon, "shadeMultiplyTexture");
  out.shadingShift = number(mtoon, "shadingShiftFactor", out.shadingShift);
  out.shadingShiftTexture = textureOf(mtoon, "shadingShiftTexture");
  if (const Json *shift = member(mtoon, "shadingShiftTexture"))
    out.shadingShiftTextureScale = number(*shift, "scale", 1.0f);
  out.shadingToony = number(mtoon, "shadingToonyFactor", out.shadingToony);
  out.giEqualization =
      number(mtoon, "giEqualizationFactor", out.giEqualization);
  out.matcapColor = colorOf(mtoon, "matcapFactor", out.matcapColor);
  out.matcapTexture = textureOf(mtoon, "matcapTexture");
  out.rimColor = colorOf(mtoon, "parametricRimColorFactor", out.rimColor);
  out.rimMultiplyTexture = textureOf(mtoon, "rimMultiplyTexture");
  out.rimLightingMix =
      number(mtoon, "rimLightingMixFactor", out.rimLightingMix);
  out.rimFresnelPower =
      number(mtoon, "parametricRimFresnelPowerFactor", out.rimFresnelPower);
  out.rimLift = number(mtoon, "parametricRimLiftFactor", out.rimLift);
  const std::string width = text(mtoon, "outlineWidthMode");
  out.outlineWidthMode =
      width == "worldCoordinates"    ? PhVrmMToon::OutlineWidth::World
      : width == "screenCoordinates" ? PhVrmMToon::OutlineWidth::Screen
                                     : PhVrmMToon::OutlineWidth::None;
  out.outlineWidth = number(mtoon, "outlineWidthFactor", 0.0f);
  out.outlineWidthMultiplyTexture =
      textureOf(mtoon, "outlineWidthMultiplyTexture");
  out.outlineColor = colorOf(mtoon, "outlineColorFactor", out.outlineColor);
  out.outlineLightingMix =
      number(mtoon, "outlineLightingMixFactor", out.outlineLightingMix);
  out.uvAnimationMaskTexture = textureOf(mtoon, "uvAnimationMaskTexture");
  out.uvAnimationScrollX = number(mtoon, "uvAnimationScrollXSpeedFactor", 0);
  out.uvAnimationScrollY = number(mtoon, "uvAnimationScrollYSpeedFactor", 0);
  out.uvAnimationRotation = number(mtoon, "uvAnimationRotationSpeedFactor", 0);
}

// 0.x's MToon, as UniVRM migrates it to 1.0.
void readMToon0(const Json &properties, PhVrmMToon &out) {
  const Json *floats = member(properties, "floatProperties");
  const Json *vectors = member(properties, "vectorProperties");
  const Json *textures = member(properties, "textureProperties");
  const auto f = [&](const char *key, float fallback) {
    return floats ? number(*floats, key, fallback) : fallback;
  };
  static const Json kNone = Json::object();
  const auto v = [&](const char *key) -> const Json & {
    return list(vectors ? *vectors : kNone, key);
  };
  const auto t = [&](const char *key) {
    const Json *index = textures ? member(*textures, key) : nullptr;
    return index && index->is_number_integer() ? index->get<int>() : -1;
  };
  // Unity's colours, display-encoded.
  const auto c = [&](const char *key, PhColor fallback) {
    const Json &rgba = v(key);
    if (rgba.size() < 3 || !rgba[0].is_number())
      return fallback;
    return PhColor(linearOf(rgba[0].get<float>()),
                   linearOf(rgba[1].get<float>()),
                   linearOf(rgba[2].get<float>()), 1.0f);
  };
  out.shadeColor = c("_ShadeColor", out.shadeColor);
  out.shadeMultiplyTexture = t("_ShadeTexture");
  if (out.normalTexture < 0)
    out.normalTexture = t("_BumpMap");
  out.normalScale = f("_BumpScale", out.normalScale);
  // 0.x steps smoothly from shift to shift + (1 - toony) of a lambert
  // stretched to -1..1; 1.0 linearly from -1 + toony to 1 - toony of the
  // lambert plus its shift. The same width, from the same start.
  const float toony = f("_ShadeToony", 0.9f);
  out.shadingToony = (1.0f + toony) * 0.5f;
  out.shadingShift = -1.0f + out.shadingToony - f("_ShadeShift", 0.0f);
  // 0.x darkens the lambert where its grade map is dark: (N.L/2 + 1/2) times
  // 1 - rate (1 - map). As 1.0's shift map that is a shift of
  // -rate + rate map (the push is the same; how steep N.L is, is not).
  if (const int grade = t("_ShadingGradeTexture"); grade >= 0) {
    const float rate = f("_ShadingGradeRate", 1.0f);
    out.shadingShiftTexture = grade;
    out.shadingShiftTextureScale = rate;
    out.shadingShift -= rate;
  }
  out.giEqualization = 1.0f - f("_IndirectLightIntensity", 0.1f);
  out.matcapTexture = t("_SphereAdd");
  out.rimColor = c("_RimColor", out.rimColor);
  out.rimMultiplyTexture = t("_RimTexture");
  out.rimLightingMix = f("_RimLightingMix", 0.0f);
  out.rimFresnelPower = f("_RimFresnelPower", 1.0f);
  out.rimLift = f("_RimLift", 0.0f);
  // Its widths are in centimetres, or hundredths of the screen.
  const int width = static_cast<int>(f("_OutlineWidthMode", 0));
  out.outlineWidthMode = width == 1   ? PhVrmMToon::OutlineWidth::World
                         : width == 2 ? PhVrmMToon::OutlineWidth::Screen
                                      : PhVrmMToon::OutlineWidth::None;
  out.outlineWidth = f("_OutlineWidth", 0.0f) * 0.01f;
  out.outlineWidthMultiplyTexture = t("_OutlineWidthTexture");
  out.outlineColor = c("_OutlineColor", out.outlineColor);
  // A fixed colour (mode 0) does not take the light.
  out.outlineLightingMix =
      f("_OutlineColorMode", 0) == 1 ? f("_OutlineLightingMix", 1.0f) : 0.0f;
  out.uvAnimationMaskTexture = t("_UvAnimMaskTexture");
  out.uvAnimationScrollX = f("_UvAnimScrollX", 0.0f);
  out.uvAnimationScrollY = f("_UvAnimScrollY", 0.0f);
  out.uvAnimationRotation = f("_UvAnimRotation", 0.0f);
  out.transparentWithZWrite = f("_BlendMode", 0) == 3;
  // Unity's queue, of which the blended start at 3000 (VRoid's eyes and
  // lashes run 3000 to 4500).
  if (const Json *queue = member(properties, "renderQueue");
      queue && queue->is_number_integer())
    out.renderQueueOffset = queue->get<int>() - 3000;
  // Unity's tiling: offset, then scale, with V running up.
  if (out.uvScale == PhVector2f(1.0f, 1.0f) &&
      out.uvOffset == PhVector2f::Zero())
    if (const Json &st = v("_MainTex"); st.size() == 4 && st[0].is_number()) {
      out.uvScale = PhVector2f(st[2].get<float>(), st[3].get<float>());
      out.uvOffset = PhVector2f(
          st[0].get<float>(), gltfOffsetV(out.uvScale.y(), st[1].get<float>()));
    }
}

void readMaterials(const Json &root, const Json *legacy, PhVrmModel &out) {
  const Json &materials = list(root, "materials");
  out.materials.resize(materials.size());
  for (size_t i = 0; i < materials.size(); ++i) {
    const Json &material = materials[i];
    const Json *properties = nullptr;
    if (legacy) {
      // 0.x names its MToon by the material's name.
      const std::string name = text(material, "name");
      for (const Json &candidate : list(*legacy, "materialProperties"))
        if (text(candidate, "name") == name &&
            text(candidate, "shader") == "VRM/MToon")
          properties = &candidate;
      if (!properties)
        continue;
    }
    const Json *extensions = member(material, "extensions");
    const Json *mtoon =
        extensions ? member(*extensions, "VRMC_materials_mtoon") : nullptr;
    if (!legacy && !mtoon)
      continue;
    PhVrmMToon m;
    readCoreMaterial(material, m);
    if (mtoon)
      readMToon1(*mtoon, m);
    else
      readMToon0(*properties, m);
    out.materials[i] = m;
  }
}

} // namespace

PhVector3f PhVrmModel::forward() const {
  return PhVector3f(0, 0, legacy ? 1.0f : -1.0f);
}

PhVector3f PhVrmModel::left() const {
  return PhVector3f(legacy ? -1.0f : 1.0f, 0, 0);
}

const PhVrmExpression *PhVrmModel::findExpression(std::string_view name) const {
  for (const auto &expression : expressions)
    if (expression.name == name)
      return &expression;
  return nullptr;
}

std::optional<PhVrmModel> phParseVrm(std::string_view json) {
  const Json root = Json::parse(json, nullptr, false);
  if (root.is_discarded())
    return std::nullopt;
  const Json *extensions = member(root, "extensions");
  if (!extensions)
    return std::nullopt;
  const Json &nodes = list(root, "nodes");
  const Json &materials = list(root, "materials");

  PhVrmModel out;
  if (const Json *vrm = member(*extensions, "VRMC_vrm")) {
    out.specVersion = text(*vrm, "specVersion");
    readVrm1(*vrm, nodes.size(), materials.size(), out);
    if (const Json *springBone = member(*extensions, "VRMC_springBone"))
      readSpringBone1(*springBone, nodes.size(), out);
    readMaterials(root, nullptr, out);
  } else if (const Json *legacy = member(*extensions, "VRM")) {
    out.specVersion = text(*legacy, "specVersion");
    out.legacy = true;
    readVrm0(*legacy, nodes, materials, out);
    readMaterials(root, legacy, out);
  } else {
    return std::nullopt;
  }
  return out;
}

std::optional<PhVrmModel> phReadVrm(const std::string &path) {
  // A glTF binary: its header, then the JSON chunk's length and type.
  constexpr uint32_t kMagic = 0x46546C67; // "glTF"
  constexpr uint32_t kJson = 0x4E4F534A;  // "JSON"
  std::ifstream in(PhFilePath::fromUtf8(path), std::ios::binary);
  uint32_t header[5] = {};
  if (!in.read(reinterpret_cast<char *>(header), sizeof header) ||
      header[0] != kMagic || header[1] != 2 || header[4] != kJson ||
      header[3] > header[2])
    return std::nullopt;
  std::string json(header[3], '\0');
  if (!in.read(json.data(), static_cast<std::streamsize>(json.size())))
    return std::nullopt;
  return phParseVrm(json);
}
