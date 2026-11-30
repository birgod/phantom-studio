#include "PhVrmModel.hpp"

#include <os/PhFilePath.hpp>

#include <cstdint>
#include <fstream>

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
                                const Json &source, size_t nodeCount) {
  PhVrmExpression out;
  out.name = name;
  out.preset = preset;
  for (const Json &bind : list(source, "morphTargetBinds")) {
    const int node = index(bind, "node");
    const int target = index(bind, "index");
    if (node >= 0 && static_cast<size_t>(node) < nodeCount && target >= 0)
      out.morphs.push_back({node, target, number(bind, "weight", 1.0f)});
  }
  out.materialBinds = list(source, "materialColorBinds").size() +
                      list(source, "textureTransformBinds").size();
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

void readVrm1(const Json &vrm, size_t nodeCount, PhVrmModel &out) {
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
            out.expressions.push_back(
                readExpression1(name, preset, expression, nodeCount));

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

void readVrm0(const Json &vrm, const Json &nodes, PhVrmModel &out) {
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
      expression.materialBinds = list(group, "materialValues").size();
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

  PhVrmModel out;
  if (const Json *vrm = member(*extensions, "VRMC_vrm")) {
    out.specVersion = text(*vrm, "specVersion");
    readVrm1(*vrm, nodes.size(), out);
  } else if (const Json *legacy = member(*extensions, "VRM")) {
    out.specVersion = text(*legacy, "specVersion");
    out.legacy = true;
    readVrm0(*legacy, nodes, out);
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
