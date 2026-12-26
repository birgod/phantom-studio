#include "scene/3d/components/PhModelComponent3d.hpp"

#include "PhEngine.hpp"
#include "asset/PhAsset.hpp"
#include "asset/PhAssetMeta.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhLease.hpp"
#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMaterial3dResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshCopiesComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhMorphTargetsComponent3d.hpp"
#include "scene/3d/components/PhSkinComponent3d.hpp"
#include "scene/3d/components/physics/PhActuatorComponent3d.hpp"
#include "scene/3d/components/physics/PhColliderComponent3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "serialization/PhIdRemap.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using Members = std::map<std::string, PhVariant>;
using Material = std::shared_ptr<PhMaterial3dResource>;

constexpr uint32_t kMade = static_cast<uint32_t>(PhNodeFlag::OfPrefab) |
                           static_cast<uint32_t>(PhNodeFlag::NotSerializable);

// What the file puts on a node, of what the model's root has; the rest is there
// for a person to set.
bool isOfTheFile(const PhComponent &component) {
  const auto isAny = [&]<typename... Types>() {
    return (dynamic_cast<const Types *>(&component) || ...);
  };
  return isAny.template operator()<
      PhMeshComponent3d, PhMeshRendererComponent3d, PhMorphTargetsComponent3d,
      PhSkinComponent3d, PhMeshCopiesComponent3d, PhCameraComponent3d,
      PhLightComponent3d, PhRigidBodyComponent3d, PhColliderComponent3d,
      PhJointComponent3d, PhActuatorComponent3d>();
}

void forEachNode(PhNode3d &node, const std::function<void(PhNode3d &)> &tell) {
  tell(node);
  for (auto *child : node.children())
    forEachNode(*child, tell);
}

void mark(PhNode3d &node, bool made) {
  forEachNode(node, [&](PhNode3d &each) {
    each.setFlags(made ? each.flags() | kMade : each.flags() & ~kMade);
  });
}

// Ids that follow from `seed` and where in the model each thing is: made again,
// here or on another machine, it is known by the same.
class Naming {
public:
  explicit Naming(const std::string &seed) : _seed(seed) {}

  void name(PhNode3d &root) {
    nameParts(root, {});
    // The one reference that is kept as an id.
    forEachNode(root, [&](PhNode3d &node) {
      for (auto *body : node.getComponents<PhRigidBodyComponent3d>()) {
        std::vector<std::string> passes = body->collisionExclusions();
        if (passes.empty())
          continue;
        for (std::string &id : passes)
          if (const auto now = _now.find(id); now != _now.end())
            id = now->second;
        body->setCollisionExclusions(std::move(passes));
      }
    });
  }

private:
  void nameParts(PhNode3d &node, const std::string &path) {
    std::unordered_map<std::string, int> seen;
    for (PhComponent *component : node.nodeComponents()) {
      const std::string type = component->typeName();
      give(*component, std::format("{}:{}#{}", path, type, seen[type]++));
    }
    seen.clear();
    for (PhNode3d *child : node.children()) {
      const std::string name = child->name();
      const std::string at = std::format("{}/{}#{}", path, name, seen[name]++);
      give(*child, at);
      nameParts(*child, at);
    }
  }
  void give(PhObject &object, const std::string &place) {
    std::string id = PhIdRemap::derived(_seed, place);
    _now.emplace(object.id(), id);
    object.setId(std::move(id));
  }

  const std::string &_seed;
  std::unordered_map<std::string, std::string> _now;
};

Material findMaterial(const std::string &id) {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  if (id.empty() || !resources)
    return nullptr;
  auto found = resources->findById(id);
  if (!found)
    if (auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>()) {
      assets->openAssetById(PhSubAsset::ownerOf(id));
      found = resources->findById(id);
    }
  return std::dynamic_pointer_cast<PhMaterial3dResource>(found);
}

// What draws with a material: a renderer, or the copies of a mesh.
std::vector<Material> materialsOn(const PhComponent3d &drawer) {
  if (const auto *renderer =
          dynamic_cast<const PhMeshRendererComponent3d *>(&drawer))
    return renderer->materials();
  std::vector<Material> all;
  if (const auto *copies =
          dynamic_cast<const PhMeshCopiesComponent3d *>(&drawer))
    for (const auto &each : copies->materials())
      all.push_back(each);
  return all;
}

void setMaterialOn(PhComponent3d &drawer, uint32_t slot,
                   const Material &material) {
  if (auto *renderer = dynamic_cast<PhMeshRendererComponent3d *>(&drawer)) {
    if (renderer->getMaterialAt(slot) != material)
      renderer->setMaterialAt(slot, material);
    return;
  }
  auto *copies = dynamic_cast<PhMeshCopiesComponent3d *>(&drawer);
  auto surface =
      std::dynamic_pointer_cast<PhSurfaceMaterial3dResource>(material);
  if (!copies || !surface)
    return;
  auto all = copies->materials();
  if (slot >= all.size() || all[slot] == surface)
    return;
  all[slot] = std::move(surface);
  copies->setMaterials(std::move(all));
}

} // namespace

struct PhModelComponent3d::Impl {
  // One place of a drawer a material of the model's is in.
  struct Worn {
    PhRef<PhComponent3d> drawer;
    uint32_t slot = 0;
    std::string name;
    Material own;
  };

  PhModelComponent3d &owner;
  PhRef<PhSceneContainer3dResource> model;
  Members materials;
  float scale = 1.0f;

  PhRef<PhNode3d> host;
  std::vector<PhRef<PhNode3d>> nodes; // the made ones right under the host
  std::vector<PhRef<PhComponent>> components; // and on it
  std::vector<Worn> worn;
  std::vector<std::string> slots; // the names of those that are worn

  std::shared_ptr<PhSceneContainer3dResource> builtFrom;
  uint64_t builtVersion = 0;
  bool isStale = true;
  bool isLetGo = false;
  bool isAsked = false; // for a build, by the next step

  explicit Impl(PhModelComponent3d &owner) : owner(owner) {}

  bool isBehind() const {
    const auto from = model.shared();
    return isStale || from != builtFrom ||
           (from && (from->contentsVersion() != builtVersion ||
                     (from->isLoaded() && from->scale() != scale)));
  }

  void drop() {
    PhNode3d *on = host.get();
    for (const auto &each : std::exchange(nodes, {}))
      if (PhNode3d *node = each.get(); on && node && node->parent() == on)
        if (auto gone = on->takeChildNode(node))
          gone->invalidateTreeRefs();
    for (const auto &each : std::exchange(components, {}))
      if (PhComponent *component = each.get();
          on && component && component->ownerNode() == on)
        if (const auto gone = on->detachNodeComponent(component))
          gone->invalidateRefs();
    worn.clear();
    slots.clear();
  }

  // Makes the model's nodes and components on the host. What is left of its
  // root, the rest that is on it, is returned; null for a model that is not
  // there, or has nothing in it.
  std::unique_ptr<PhNode3d> build() {
    isStale = false;
    // The same meshes and pictures are shown again: in use all the while, they
    // stay on the GPU.
    std::vector<PhLease<PhResource>> held;
    if (builtFrom) {
      const auto contents = builtFrom->lockContents();
      for (const auto &entry : builtFrom->resourceEntries())
        if (entry.resource && entry.resource->isEnabled())
          held.emplace_back(entry.resource);
    }

    builtFrom = model.shared();
    builtVersion = 0;
    PhNode3d *on = owner.node();
    if (!builtFrom || !on) {
      drop();
      return nullptr;
    }
    const auto contents = builtFrom->lockContents();
    builtVersion = builtFrom->contentsVersion();
    drop();
    if (!builtFrom->isLoaded())
      return nullptr;
    auto root = PhScene3dArchive::instantiateContainer(*builtFrom);
    if (!root)
      return nullptr;
    host = PhRef<PhNode3d>(on);
    follow(*on, builtFrom->scale());
    Naming(owner.id()).name(*root);
    forEachNode(*root, [&](PhNode3d &node) {
      for (auto *skin : node.getComponents<PhSkinComponent3d>())
        skin->setSkeleton(host);
    });
    readMaterials(*root);
    for (const Worn &each : worn)
      wear(each);

    size_t at = 0;
    for (PhNode3d *child : root->children()) {
      auto taken = root->takeChildNode(child);
      mark(*child, true);
      nodes.emplace_back(child);
      // Before those a person put there, which a path may be the same of.
      on->insertChildNode(std::move(taken), at++);
    }
    for (PhComponent *component : root->nodeComponents())
      if (isOfTheFile(*component)) {
        auto taken = root->detachNodeComponent(component);
        taken->setFlag(PhComponentFlag::OfModel);
        components.emplace_back(component);
        on->insertNodeComponent(std::move(taken), SIZE_MAX);
      }
    return root;
  }

  void follow(PhNode3d &on, float now) {
    if (now == scale)
      return;
    PhTransformf &at = on.transform();
    at.setScale(at.scale() * (now / scale));
    scale = now;
    owner.notifyPropertyChanged("modelScale");
  }

  void readMaterials(PhNode3d &root) {
    // By what the file calls them, not by where in it they are: that is another
    // place once one more comes before it.
    std::unordered_map<const PhMaterial3dResource *, std::string> names;
    std::unordered_map<std::string, int> seen;
    for (const auto &entry : builtFrom->materials()) {
      const std::string &name = entry.name.empty() ? entry.id : entry.name;
      const int nth = ++seen[name];
      names.emplace(entry.material.get(),
                    nth == 1 ? name : std::format("{} ({})", name, nth));
    }
    forEachNode(root, [&](PhNode3d &node) {
      for (PhComponent *component : node.nodeComponents()) {
        auto *drawer = dynamic_cast<PhComponent3d *>(component);
        if (!drawer)
          continue;
        const auto all = materialsOn(*drawer);
        for (uint32_t slot = 0; slot < all.size(); ++slot)
          if (const auto name = names.find(all[slot].get());
              name != names.end())
            worn.push_back(
                {PhRef<PhComponent3d>(drawer), slot, name->second, all[slot]});
      }
    });
    for (const auto &entry : builtFrom->materials()) {
      const std::string &name = names[entry.material.get()];
      if (std::ranges::find(worn, name, &Worn::name) != worn.end())
        slots.push_back(name);
    }
  }

  void wear(const Worn &each) const {
    PhComponent3d *drawer = each.drawer.get();
    if (!drawer)
      return;
    const auto given = materials.find(each.name);
    const Material other = given != materials.end() && given->second.isString()
                               ? findMaterial(given->second.toString())
                               : nullptr;
    setMaterialOn(*drawer, each.slot, other ? other : each.own);
  }

  void setMade(bool made) {
    for (const auto &each : nodes)
      if (PhNode3d *node = each.get())
        mark(*node, made);
    for (const auto &each : components)
      if (PhComponent *component = each.get())
        component->setFlag(PhComponentFlag::OfModel, made);
  }
};

PhModelComponent3d::PhModelComponent3d()
    : _impl(std::make_unique<Impl>(*this)) {}
PhModelComponent3d::~PhModelComponent3d() = default;

PhRef<PhSceneContainer3dResource> PhModelComponent3d::model() const {
  return _impl->model;
}

void PhModelComponent3d::setModel(PhRef<PhSceneContainer3dResource> model) {
  if (_impl->model.shared() == model.shared())
    return;
  _impl->model = std::move(model);
  if (isLoaded())
    preparePart();
  notifyPropertyChanged("model");
}

PhVariant PhModelComponent3d::materials() const {
  return PhVariant(std::make_shared<Members>(_impl->materials));
}

void PhModelComponent3d::setMaterials(const PhVariant &materials) {
  const auto given = materials.getAs<Members>();
  _impl->materials = given ? *given : Members();
  for (const Impl::Worn &each : _impl->worn)
    _impl->wear(each);
  notifyPropertyChanged("materials");
}

PhVariant PhModelComponent3d::materialSlots() const {
  auto slots = std::make_shared<std::vector<PhVariant>>();
  for (const std::string &name : _impl->slots)
    slots->emplace_back(std::make_shared<Members>(Members{
        {"name", PhVariant(name)},
        {"label", PhVariant(name)},
        {"type", PhVariant(std::string("material"))},
        {"empty", PhVariant(std::string("The model's own"))},
        {"description",
         PhVariant(std::string("What is drawn in place of the model's own."))},
    }));
  return PhVariant(std::move(slots));
}

float PhModelComponent3d::modelScale() const { return _impl->scale; }

void PhModelComponent3d::setModelScale(float scale) {
  if (std::isfinite(scale) && scale > 0.0f)
    _impl->scale = scale;
}

PhDiagnostic PhModelComponent3d::status() const {
  const auto model = _impl->model.shared();
  if (!model)
    return PhDiagnostic::info("Choose a model.");
  if (!model->isLoaded())
    return PhDiagnostic::error("The model's file could not be read.");
  std::string gone;
  for (const auto &[name, material] : _impl->materials)
    if (std::ranges::find(_impl->slots, name) == _impl->slots.end())
      gone += (gone.empty() ? "" : ", ") + name;
  if (!gone.empty() && _impl->builtFrom == model)
    return PhDiagnostic::warning(
        "The model no longer has these materials, which another was to stand "
        "in for: " +
        gone);
  return PhDiagnostic::ok({});
}

std::unique_ptr<PhNode3d>
PhModelComponent3d::place(std::shared_ptr<PhSceneContainer3dResource> model) {
  if (!model)
    return nullptr;
  auto node = std::make_unique<PhNode3d>();
  auto part = std::make_shared<PhModelComponent3d>();
  part->_impl->scale = model->scale();
  part->_impl->model = std::move(model);
  node->addComponent(part);
  const auto root = part->_impl->build();
  if (!root)
    return nullptr;
  node->transform() = root->transform();
  for (PhComponent *component : root->nodeComponents())
    node->insertNodeComponent(root->detachNodeComponent(component), SIZE_MAX);
  return node;
}

PhModelComponent3d *PhModelComponent3d::madeBy(const PhComponent3d &drawer) {
  for (PhNode3d *node = drawer.node(); node; node = node->parent()) {
    if (auto *part = node->getComponent<PhModelComponent3d>();
        part &&
        std::ranges::any_of(part->_impl->worn, [&](const Impl::Worn &each) {
          return each.drawer.get() == &drawer;
        }))
      return part;
    if (!node->hasFlag(PhNodeFlag::OfPrefab))
      break;
  }
  return nullptr;
}

PhVariant
PhModelComponent3d::materialsWith(const PhMaterial3dResource &material,
                                  const PhComponent3d &drawer,
                                  std::optional<uint32_t> slot) const {
  auto changed = std::make_shared<Members>(_impl->materials);
  for (const Impl::Worn &each : _impl->worn)
    if (each.drawer.get() == &drawer && (!slot || each.slot == *slot))
      (*changed)[each.name] = PhVariant(material.id());
  return PhVariant(std::move(changed));
}

bool PhModelComponent3d::madeNode(const PhSceneNode &child) const {
  return !_impl->isLetGo &&
         std::ranges::any_of(_impl->nodes, [&](const auto &each) {
           return each.get() == &child;
         });
}

void PhModelComponent3d::preparePart() {
  _impl->isAsked = false;
  if (!_impl->isBehind() || !node())
    return;
  _impl->build();
  for (const char *each : {"materialSlots", "status"})
    notifyPropertyChanged(each);
}

void PhModelComponent3d::letPartGo() {
  _impl->isLetGo = true;
  _impl->setMade(false);
}

void PhModelComponent3d::takePartBack() {
  _impl->isLetGo = false;
  _impl->setMade(true);
}

void PhModelComponent3d::onLoad() { preparePart(); }

// As it was posed while it played: made anew by the next preparePart().
void PhModelComponent3d::onStop() { _impl->isStale = true; }

void PhModelComponent3d::onUpdateContent() {
  if (_impl->isAsked || !_impl->isBehind())
    return;
  // Between two steps, as any other change of what is in the scene.
  if (PhSceneRuntime *runtime = PhSceneRuntime::stepping()) {
    _impl->isAsked = true;
    runtime->postTask([part = PhRef<PhModelComponent3d>(this)](PhScene &) {
      if (PhModelComponent3d *held = part.get())
        held->preparePart();
    });
  } else {
    preparePart();
  }
}

void PhModelComponent3d::onOwnerChanged() {
  PhNode3d *host = _impl->host.get();
  // A node that goes takes all on it along, and still has this one meanwhile.
  if (ownerNode() || !host || _impl->isLetGo ||
      host->getComponentIndex(this) != SIZE_MAX)
    return;
  _impl->drop();
  _impl->isStale = true;
}

PH_REGISTRATION {
  using Model = PhModelComponent3d;
  PhType<Model>("ModelComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Label, "Model")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "An imported model, here as its asset has it: when the file is "
                "read again, or the asset's scale is another, every place it "
                "is used in changes. Unpack it from the Outliner to change "
                "the nodes in it.")
      .property("model", &Model::model, &Model::setModel)
      // Its parts are used by what draws them.
      .meta(PhMeta::NoLease)
      .meta(PhMeta::Description, "The model's asset.")
      .property("materials", &Model::materials, &Model::setMaterials)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "materialSlots")
      .meta(PhMeta::Description,
            "Materials that are drawn in place of the model's own, by the "
            "names the file has for those. They stay when it is read again.")
      .readOnlyProperty("materialSlots", &Model::materialSlots)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The model's own materials: a list of {name, label, type, "
            "description, empty}.")
      .property("modelScale", &Model::modelScale, &Model::setModelScale)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The asset's scale the node's own has in it already.")
      .readOnlyProperty("status", &Model::status)
      .meta(PhMeta::Description, "Whether the model is there, and whole.");
}
