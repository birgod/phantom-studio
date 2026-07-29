#include "PhScriptSource.hpp"
#include "PhReflection.hpp"
#include "PhScriptResource.hpp"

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

bool PhScriptSource::empty() const { return sourceCode().empty(); }

// Only the enum is reflected. PhScriptSource itself is an internal aggregate:
// the host publishes its fields as ordinary properties, so the asset reference
// goes through the same refType path every other resource handle uses instead
// of needing reference support inside a value type.
PH_REGISTRATION {
  PhEnum<PhScriptSourceMode>("PhScriptSourceMode")
      .module("Scripting")
      .value("Asset", PhScriptSourceMode::Asset)
      .value("Embedded", PhScriptSourceMode::Embedded);
}
