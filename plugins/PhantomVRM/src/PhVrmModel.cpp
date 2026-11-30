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
  const auto index = node.get<int64_t>();
  if (index >= 0 && static_cast<size_t>(index) < nodeCount)
    out.bones[static_cast<size_t>(*bone)] = static_cast<int>(index);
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
}

void readVrm0(const Json &vrm, size_t nodeCount, PhVrmModel &out) {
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
}

} // namespace

std::optional<PhVrmModel> phParseVrm(std::string_view json) {
  const Json root = Json::parse(json, nullptr, false);
  if (root.is_discarded())
    return std::nullopt;
  const Json *extensions = member(root, "extensions");
  if (!extensions)
    return std::nullopt;
  const Json *nodes = member(root, "nodes");
  const size_t nodeCount = nodes && nodes->is_array() ? nodes->size() : 0;

  PhVrmModel out;
  if (const Json *vrm = member(*extensions, "VRMC_vrm")) {
    out.specVersion = text(*vrm, "specVersion");
    readVrm1(*vrm, nodeCount, out);
  } else if (const Json *legacy = member(*extensions, "VRM")) {
    out.specVersion = text(*legacy, "specVersion");
    out.legacy = true;
    readVrm0(*legacy, nodeCount, out);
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
