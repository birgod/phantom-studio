#include "PhComponentClipboard.hpp"
#include "PhComponent3d.hpp"
#include "PhLayerComponent.hpp"
#include "PhScene3dArchive.hpp"
#include "PhSceneCompositeArchive.hpp"
#include "PhSceneObjectDirectory.hpp"

namespace {
constexpr const char *kKindKey = "phantomComponentKind";
constexpr const char *kComponentKey = "component";
} // namespace

std::string phCopyComponent(const PhSceneObject &component) {
  PhArchive values;
  std::string_view kind;
  if (auto *c3 = dynamic_cast<const PhComponent3d *>(&component)) {
    if (c3->hasFlag(PhComponentFlag::EditorOnly))
      return {};
    values = PhScene3dArchive::saveComponent(*c3);
    kind = PhSceneObjectKind::Component3d;
  } else if (auto *c2 = dynamic_cast<const PhLayerComponent *>(&component)) {
    if (c2->hasFlag(PhComponentFlag::EditorOnly))
      return {};
    values = PhSceneCompositeArchive::saveComponent(*c2);
    kind = PhSceneObjectKind::LayerComponent;
  }
  if (!values.isObject())
    return {};
  PhArchive doc = PhArchive::object();
  doc[kKindKey] = PhArchive(std::string(kind));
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

std::shared_ptr<PhComponent3d> phPasteComponent3d(std::string_view text) {
  auto copy = phReadCopiedComponent(text);
  if (!copy || copy->kind != PhSceneObjectKind::Component3d)
    return nullptr;
  return PhScene3dArchive::instantiateComponent(copy->values);
}

std::shared_ptr<PhLayerComponent> phPasteLayerComponent(std::string_view text) {
  auto copy = phReadCopiedComponent(text);
  if (!copy || copy->kind != PhSceneObjectKind::LayerComponent)
    return nullptr;
  return PhSceneCompositeArchive::instantiateComponent(copy->values);
}
