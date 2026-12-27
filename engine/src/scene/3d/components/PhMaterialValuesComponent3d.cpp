#include "scene/3d/components/PhMaterialValuesComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/3d/PhGraphMaterial3dResource.hpp"
#include "resource/graph/PhShaderGraphResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <map>
#include <utility>
#include <vector>

namespace {

using Members = std::map<std::string, PhVariant>;
using Material = std::shared_ptr<PhGraphMaterial3dResource>;

// A renderer's slot that is drawn with the copy.
struct Slot {
  PhRef<PhMeshRendererComponent3d> renderer;
  uint32_t index = 0;
};

Material firstUnder(const PhNode3d &node) {
  for (const auto *renderer : node.getComponents<PhMeshRendererComponent3d>())
    for (const auto &each : renderer->materials())
      if (auto drawn =
              std::dynamic_pointer_cast<PhGraphMaterial3dResource>(each))
        return drawn;
  for (const auto *child : node.children())
    if (auto drawn = firstUnder(*child))
      return drawn;
  return nullptr;
}

Material materialOf(const PhMaterialValuesComponent3d &component) {
  if (auto chosen = component.material().shared())
    return chosen;
  const auto *node = component.node();
  return node ? firstUnder(*node) : nullptr;
}

// Whether a node further down sets values of `material` itself.
bool hasItsOwn(const PhNode3d &node, const Material &material) {
  return std::ranges::any_of(node.getComponents<PhMaterialValuesComponent3d>(),
                             [&](const PhMaterialValuesComponent3d *each) {
                               return each->isEnabled() &&
                                      materialOf(*each) == material;
                             });
}

void findSlots(const PhNode3d &node, const Material &material,
               std::vector<Slot> &slots) {
  for (auto *renderer : node.getComponents<PhMeshRendererComponent3d>()) {
    const auto materials = renderer->materials();
    for (uint32_t index = 0; index < materials.size(); ++index)
      if (materials[index] == material)
        slots.push_back({PhRef<PhMeshRendererComponent3d>(renderer), index});
  }
  for (const auto *child : node.children())
    if (!hasItsOwn(*child, material))
      findSlots(*child, material, slots);
}

} // namespace

struct PhMaterialValuesComponent3d::Impl {
  PhRef<PhGraphMaterial3dResource> material;
  PhVariant values = PhVariant(std::make_shared<Members>());

  Material drawn; // the copy
  std::vector<Slot> slots;
  // What `parameters` was last told for.
  Material toldFor;
  std::shared_ptr<const PhShaderGraphProgram> toldProgram;
  PhStatus status;

  void letGo(const std::vector<Slot> &kept = {}) {
    for (const Slot &slot : slots) {
      auto *renderer = slot.renderer.get();
      if (!renderer || renderer->getLiveMaterialAt(slot.index) != drawn ||
          std::ranges::any_of(kept, [&](const Slot &each) {
            return each.renderer.get() == renderer && each.index == slot.index;
          }))
        continue;
      renderer->setLiveMaterialAt(slot.index, nullptr);
    }
    slots.clear();
  }
};

PhMaterialValuesComponent3d::PhMaterialValuesComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhMaterialValuesComponent3d::~PhMaterialValuesComponent3d() { _impl->letGo(); }

PhRef<PhGraphMaterial3dResource> PhMaterialValuesComponent3d::material() const {
  return _impl->material.shared();
}

void PhMaterialValuesComponent3d::setMaterial(
    PhRef<PhGraphMaterial3dResource> material) {
  auto held = material.shared();
  if (_impl->material.shared() == held)
    return;
  _impl->material = std::move(held);
  notifyPropertyChanged("material");
  notifyPropertyChanged("parameters");
}

const PhVariant &PhMaterialValuesComponent3d::values() const {
  return _impl->values;
}

void PhMaterialValuesComponent3d::setValues(const PhVariant &values) {
  const auto members = values.getAs<Members>();
  _impl->values =
      PhVariant(std::make_shared<Members>(members ? *members : Members()));
  notifyPropertyChanged("values");
}

void PhMaterialValuesComponent3d::setValue(const std::string &name,
                                           const PhVariant &value) {
  Members members = *_impl->values.getAs<Members>();
  if (value.isValid() && !value.isNull())
    members[name] = value;
  else
    members.erase(name);
  setValues(PhVariant(std::make_shared<Members>(std::move(members))));
}

PhVariant PhMaterialValuesComponent3d::parameters() const {
  using List = std::vector<PhVariant>;
  auto out = std::make_shared<List>();
  const Material material = materialOf(*this);
  const auto declared =
      material ? material->parameters().getAs<List>() : nullptr;
  if (!declared)
    return PhVariant(std::move(out));
  const auto own = material->values().getAs<Members>();
  for (const PhVariant &entry : *declared) {
    const auto fields = entry.getAs<Members>();
    if (!fields || !own || !fields->contains("name") ||
        !own->contains(fields->at("name").toString())) {
      out->push_back(entry);
      continue;
    }
    auto changed = std::make_shared<Members>(*fields);
    PhVariant value = own->at(fields->at("name").toString());
    // The numbers it leaves out are the graph's.
    const auto given = value.getAs<List>();
    const auto all = fields->contains("default")
                         ? fields->at("default").getAs<List>()
                         : nullptr;
    if (given && all && given->size() < all->size()) {
      auto whole = std::make_shared<List>(*all);
      std::ranges::copy(*given, whole->begin());
      value = PhVariant(std::move(whole));
    }
    (*changed)["default"] = std::move(value);
    out->emplace_back(std::move(changed));
  }
  return PhVariant(std::move(out));
}

PhDiagnostic PhMaterialValuesComponent3d::status() const {
  return _impl->status.get();
}

void PhMaterialValuesComponent3d::lateUpdateContent() {
  Impl &impl = *_impl;
  const Material material = materialOf(*this);
  const auto graph = material ? material->graph().shared() : nullptr;
  auto program = graph ? graph->program() : nullptr;
  bool isTold = impl.toldFor == material && impl.toldProgram == program;
  impl.toldFor = material;
  impl.toldProgram = std::move(program);
  std::vector<Slot> slots;
  if (material && node())
    findSlots(*node(), material, slots);
  impl.letGo(slots);
  if (!impl.drawn && !slots.empty())
    impl.drawn = std::make_shared<PhGraphMaterial3dResource>();
  if (!slots.empty() && impl.drawn->drawAs(*material, impl.values))
    isTold = false;
  if (!isTold)
    notifyPropertyChanged("parameters");
  if (slots.empty()) {
    impl.drawn.reset();
    impl.status.error(material
                          ? "Nothing here is drawn with this material."
                          : "Nothing here is drawn with a graph's material.");
    return;
  }
  for (const Slot &slot : slots)
    slot.renderer.get()->setLiveMaterialAt(slot.index, impl.drawn);
  impl.slots = std::move(slots);
  impl.status.ok(impl.slots.size() == 1
                     ? std::string("Drawn with these values.")
                     : std::format("Drawn with these values in {} places.",
                                   impl.slots.size()));
}

void PhMaterialValuesComponent3d::onOwnerChanged() {
  _impl->letGo();
  PhComponent3d::onOwnerChanged();
}

void PhMaterialValuesComponent3d::onUnload() {
  _impl->letGo();
  PhComponent3d::onUnload();
}

void PhMaterialValuesComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->letGo();
  PhComponent3d::onEnabledChanged(enabled);
}

PH_REGISTRATION {
  PhType<PhMaterialValuesComponent3d>("MaterialValuesComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::Label, "Material Values")
      .typeMeta(PhMeta::Description,
                "Sets values of a shader graph's material for its node and "
                "what is under it alone, the material staying as it is. A "
                "timeline keys them.")
      .property("material", &PhMaterialValuesComponent3d::material,
                &PhMaterialValuesComponent3d::setMaterial)
      .meta(PhMeta::Description,
            "Whose values they are. None is the first drawn with a graph "
            "that is found from its node down.")
      .property("values", &PhMaterialValuesComponent3d::values,
                &PhMaterialValuesComponent3d::setValues)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::Description,
            "An object by the names the graph gives its values: a number, or "
            "a list of them for a vector or a colour (linear, 0 to 1). One "
            "left out is the material's.")
      .readOnlyProperty("parameters", &PhMaterialValuesComponent3d::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The values the graph has: a list of {name, type, description, "
            "default}, the material's own as the default.")
      .method("setValue", &PhMaterialValuesComponent3d::setValue)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "Set one value; no value is the material's own again.")
      .readOnlyProperty("status", &PhMaterialValuesComponent3d::status)
      .meta(PhMeta::Transient);
}
