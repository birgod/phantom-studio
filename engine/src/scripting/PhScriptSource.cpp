#include "scripting/PhScriptSource.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/script/PhScriptResource.hpp"

namespace {
const std::string kEmpty;
} // namespace

std::string PhScriptSource::moduleId(const std::string &ownerId) const {
  if (mode == PhScriptSourceMode::Asset) {
    // The asset's id is stable across renames, which is what a module table
    // wants; the readable path is a display concern.
    if (const auto *resource = asset.get())
      return "asset:" + resource->getId();
    return {};
  }
  return "embedded:" + ownerId;
}

const std::string &PhScriptSource::sourceCode() const {
  if (mode == PhScriptSourceMode::Embedded)
    return code;
  if (const auto *resource = asset.get())
    return resource->text();
  return kEmpty;
}

const std::string &PhScriptSource::sourceLanguage() const {
  if (mode == PhScriptSourceMode::Embedded)
    return language;
  if (const auto *resource = asset.get())
    return resource->language();
  return kEmpty;
}

PhScriptSource::PhScriptSource(const PhScriptSource &other)
    : mode(other.mode), asset(other.asset.shared()), code(other.code),
      language(other.language), className(other.className) {}

PhScriptSource &PhScriptSource::operator=(const PhScriptSource &other) {
  if (this != &other) {
    mode = other.mode;
    asset.set(other.asset.shared());
    code = other.code;
    language = other.language;
    className = other.className;
  }
  return *this;
}

bool PhScriptSource::empty() const { return sourceCode().empty(); }

PhRef<PhScriptResource> PhScriptSource::getAsset() const {
  return asset.shared();
}

void PhScriptSource::setAsset(PhRef<PhScriptResource> resource) {
  asset.set(resource.shared());
}

// Where a scripted object's script comes from, as one value.
//
// One property on PhObject rather than five, because every object now has this
// whether or not it is scripted: five strings on everything would be five rows
// in every panel, five entries in every describe, and five lines in every
// scene file.
PH_REGISTRATION {
  PhEnum<PhScriptSourceMode>("ScriptSourceMode")
      .module("Scripting")
      .value("Asset", PhScriptSourceMode::Asset)
      .value("Embedded", PhScriptSourceMode::Embedded);

  PhType<PhScriptSource>("ScriptSource")
      .module("Scripting")
      .constructor<>()
      .property(
          "mode",
          [](const PhScriptSource &s) { return static_cast<int>(s.mode); },
          [](PhScriptSource &s, int v) {
            s.mode = static_cast<PhScriptSourceMode>(v);
          })
      .meta(PhMeta::Enum, "ScriptSourceMode")
      .property("asset", &PhScriptSource::getAsset, &PhScriptSource::setAsset)
      .property(
          "code", [](const PhScriptSource &s) { return s.code; },
          [](PhScriptSource &s, const std::string &v) { s.code = v; })
      .meta(PhMeta::Widget, "code")
      .property(
          "language", [](const PhScriptSource &s) { return s.language; },
          [](PhScriptSource &s, const std::string &v) { s.language = v; })
      .meta(PhMeta::ProviderKind, "scripting")
      .property(
          "className", [](const PhScriptSource &s) { return s.className; },
          [](PhScriptSource &s, const std::string &v) { s.className = v; })
      // What PhMeta::OmitWhen asks, so an object nobody scripted writes no
      // script at all.
      .readonly_property("empty", &PhScriptSource::empty);
}
