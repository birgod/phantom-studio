#include "scripting/PhScriptSource.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/script/PhScriptResource.hpp"

namespace {
const std::string kEmpty;
} // namespace

std::string PhScriptSource::moduleId() const {
  if (const auto *resource = asset.get())
    return "asset:" + resource->getId();
  return {};
}

std::string PhScriptSource::sourceCode() const {
  if (const auto *resource = asset.get())
    return resource->text();
  return {};
}

const std::string &PhScriptSource::sourceLanguage() const {
  if (const auto *resource = asset.get())
    return resource->language();
  return kEmpty;
}

PhScriptSource::PhScriptSource(const PhScriptSource &other)
    : asset(other.asset.shared()), className(other.className) {}

PhScriptSource &PhScriptSource::operator=(const PhScriptSource &other) {
  if (this != &other) {
    asset.set(other.asset.shared());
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
// One property on PhObject rather than two, because every object has this
// whether or not it is scripted: two more rows in every panel, describe and
// scene file.
PH_REGISTRATION {
  PhType<PhScriptSource>("ScriptSource")
      .module("Scripting")
      .constructor<>()
      .property("asset", &PhScriptSource::getAsset, &PhScriptSource::setAsset)
      .meta(PhMeta::Description, "The script asset the object runs.")
      .property(
          "className", [](const PhScriptSource &s) { return s.className; },
          [](PhScriptSource &s, const std::string &v) { s.className = v; })
      .meta(PhMeta::Description,
            "The class of the script to run; empty for its only one.")
      // What PhMeta::OmitWhen asks, so an object nobody scripted writes no
      // script at all.
      .readonly_property("empty", &PhScriptSource::empty);
}
