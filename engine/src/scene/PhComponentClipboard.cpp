#include "scene/PhComponentClipboard.hpp"

#include "scene/PhComponentCatalog.hpp"
#include "scene/PhNodeComponent.hpp"
#include "scene/PhSceneNodeArchive.hpp"

namespace {
constexpr const char *kKindKey = "phantomComponentKind";
constexpr const char *kComponentKey = "component";
} // namespace

std::string phCopyComponent(const PhSceneObject &object) {
  auto *component = dynamic_cast<const PhNodeComponent *>(&object);
  if (!component || component->hasFlag(PhComponentFlag::EditorOnly))
    return {};
  const std::string kind = phComponentFamily(component->getTypeInfo());
  PhArchive values = PhSceneNodeArchive::saveComponent(*component);
  if (kind.empty() || !values.isObject())
    return {};
  PhArchive doc = PhArchive::object();
  doc[kKindKey] = PhArchive(kind);
  doc[kComponentKey] = std::move(values);
  return doc.dump(PhArchive::Format::TOML);
}

std::optional<PhCopiedComponent> phReadCopiedComponent(std::string_view text) {
  if (text.empty())
    return std::nullopt;
  bool ok = false;
  PhArchive doc =
      PhArchive::parse(std::string(text), PhArchive::Format::TOML, &ok);
  if (!ok || !doc.isObject())
    return std::nullopt;
  const PhArchive *kind = doc.find(kKindKey);
  const PhArchive *values = doc.find(kComponentKey);
  const PhArchive *type = values ? values->find("__type") : nullptr;
  if (!kind || !kind->isString() || !values || !values->isObject() || !type ||
      !type->isString())
    return std::nullopt;
  return PhCopiedComponent{kind->asString(), type->asString(), *values};
}

std::shared_ptr<PhNodeComponent> phPasteComponent(std::string_view text) {
  auto copy = phReadCopiedComponent(text);
  return copy ? PhSceneNodeArchive::instantiateComponent(copy->values)
              : nullptr;
}
