#include "PhVrmExpressionsComponent3d.hpp"

#include <device/sensor/PhSensors.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhMorphTargetsComponent3d.hpp>
#include "PhVrmComponent3d.hpp"
#include "PhVrmContainer3dResource.hpp"
#include "PhVrmFace.hpp"
#include "PhVrmLookAtComponent3d.hpp"
#include "PhVrmMToonMaterial3dResource.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <functional>
#include <unordered_map>
#include <vector>

namespace {

bool sameButCase(std::string_view a, std::string_view b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) ==
                  std::tolower(static_cast<unsigned char>(y));
         });
}

// The blend shape a bind moves, found on the avatar.
struct Bind {
  PhRef<PhNode3d> node;
  std::string target;
  float weight = 1.0f;
};

// The nodes that draw a glTF node's mesh: itself, or each primitive's child
// when it draws several (PhSceneContainer3dResource::drawsOnItself).
std::vector<PhNode3d *> drawnAt(PhNode3d &node) {
  if (node.getComponent<PhMorphTargetsComponent3d>())
    return {&node};
  std::vector<PhNode3d *> out;
  for (auto *child : node.getChildren())
    if (child->getName().starts_with("primitives_") &&
        child->getComponent<PhMorphTargetsComponent3d>())
      out.push_back(child);
  return out;
}

// A renderer's slot, drawing a material an expression changes.
struct Slot {
  PhRef<PhNode3d> node;
  uint32_t slot = 0;
  bool outline = false;
};

// A material expressions change. The container's is shared by every avatar
// made from it, so the changes go on a copy of this avatar's own, drawn in
// its place only while one shows.
struct Tinted {
  int material = -1; // glTF's index
  std::shared_ptr<PhVrmMToonMaterial3dResource> shared;
  std::shared_ptr<PhMaterial3dResource> sharedOutline;
  std::shared_ptr<PhVrmMToonMaterial3dResource> own;
  std::shared_ptr<PhVrmMToonOutlineMaterial3dResource> ownOutline;
  std::vector<Slot> slots;
  bool shows = false;
};

void eachRenderer(
    PhNode3d &node,
    const std::function<void(PhNode3d &, PhMeshRendererComponent3d &)> &visit) {
  for (auto *renderer : node.getComponents<PhMeshRendererComponent3d>())
    visit(node, *renderer);
  for (auto *child : node.getChildren())
    eachRenderer(*child, visit);
}

using Parameters = PhVrmMToonMaterial3dResource::Parameters;

PhColor Parameters::*colorOf(PhVrmExpression::ColorTarget target) {
  using Target = PhVrmExpression::ColorTarget;
  switch (target) {
  case Target::Color:
    return &Parameters::baseColor;
  case Target::EmissionColor:
    return &Parameters::emissionColor;
  case Target::ShadeColor:
    return &Parameters::shadeColor;
  case Target::MatcapColor:
    return &Parameters::matcapColor;
  case Target::RimColor:
    return &Parameters::rimColor;
  case Target::OutlineColor:
    break;
  }
  return &Parameters::outlineColor;
}

std::string targetName(PhNode3d &node, int index) {
  auto *mesh = node.getComponent<PhMeshComponent3d>();
  auto *resource = mesh ? mesh->getMesh().get() : nullptr;
  const auto source = resource ? resource->getMesh() : nullptr;
  if (!source || index < 0 ||
      static_cast<size_t>(index) >= source->getMorphTargets().size())
    return {};
  return source->getMorphTargets()[static_cast<size_t>(index)].name;
}

} // namespace

struct PhVrmExpressionsComponent3d::Impl {
  std::map<std::string, double> weights;
  PhRef<PhSensorSourceResource> device;
  std::string sensor;
  std::map<std::string, std::string> targets;
  double deviceWeight = 1.0;
  std::map<std::string, float> look;

  // The avatar's blend shapes, found once for the VRM they were found for.
  std::shared_ptr<const PhVrmModel> foundFor;
  std::vector<std::vector<Bind>> binds; // per expression
  std::vector<PhRef<PhNode3d>> driven;  // whose live weights are laid here
  std::vector<Tinted> tinted;
  // Binds on materials MToon does not draw, which are not shown.
  size_t untinted = 0;
  std::vector<float> shown;
  PhStatus status;

  static void draw(Tinted &material, bool own) {
    for (const Slot &slot : material.slots)
      if (auto *node = slot.node.get())
        for (auto *renderer : node->getComponents<PhMeshRendererComponent3d>())
          if (renderer->getMaterialAt(slot.slot) ==
              (slot.outline ? material.sharedOutline : material.shared))
            renderer->setLiveMaterialAt(
                slot.slot,
                !own ? nullptr
                : slot.outline
                    ? std::shared_ptr<PhMaterial3dResource>(material.ownOutline)
                    : material.own);
    material.shows = own;
  }

  void letGo() {
    for (auto &node : driven)
      if (auto *n = node.get())
        if (auto *morphs = n->getComponent<PhMorphTargetsComponent3d>())
          morphs->setLiveWeights({});
    for (Tinted &material : tinted)
      draw(material, false);
    driven.clear();
    tinted.clear();
    untinted = 0;
    binds.clear();
    foundFor.reset();
    shown.clear();
  }

  bool stillThere() const {
    const auto there = [](const PhRef<PhNode3d> &node) {
      return node.isValid();
    };
    return std::ranges::all_of(driven, there) &&
           std::ranges::all_of(tinted, [&](const Tinted &material) {
             return std::ranges::all_of(material.slots, [&](const Slot &slot) {
               return there(slot.node);
             });
           });
  }

  void findMaterials(PhNode3d &root, const PhVrmContainer3dResource &container,
                     const PhVrmModel &vrm) {
    const auto tint = [&](int index) {
      if (std::ranges::any_of(tinted, [&](const Tinted &material) {
            return material.material == index;
          }))
        return;
      const std::string id = "materials/" + std::to_string(index);
      auto shared = std::dynamic_pointer_cast<PhVrmMToonMaterial3dResource>(
          container.getMaterial(id));
      if (!shared) {
        ++untinted;
        return;
      }
      Tinted material;
      material.material = index;
      material.shared = shared;
      material.sharedOutline = container.getMaterial(id + "/outline");
      eachRenderer(
          root, [&](PhNode3d &node, PhMeshRendererComponent3d &renderer) {
            const auto materials = renderer.getMaterials();
            for (uint32_t slot = 0; slot < materials.size(); ++slot) {
              const auto &at = materials[slot];
              if (at && (at == material.shared || at == material.sharedOutline))
                material.slots.push_back({PhRef<PhNode3d>(&node), slot,
                                          at == material.sharedOutline});
            }
          });
      tinted.push_back(std::move(material));
    };
    for (const auto &expression : vrm.expressions) {
      for (const auto &bind : expression.colors)
        tint(bind.material);
      for (const auto &bind : expression.textureTransforms)
        tint(bind.material);
    }
  }

  // Each changed material as the expressions showing say: each moves it
  // from the container's (as it is now, edited perhaps) towards its target,
  // as far as it shows, and the moves add up.
  void tint(const PhVrmModel &vrm) {
    for (Tinted &material : tinted) {
      const Parameters &base = material.shared->getParameters();
      Parameters p = base;
      bool any = false;
      for (size_t e = 0; e < vrm.expressions.size() && e < shown.size(); ++e) {
        const float w = shown[e];
        if (w <= 0.0f)
          continue;
        for (const auto &bind : vrm.expressions[e].colors) {
          if (bind.material != material.material)
            continue;
          const auto member = colorOf(bind.target);
          const PhColor &from = base.*member;
          PhColor &to = p.*member;
          to = PhColor(to.r + (bind.value.r - from.r) * w,
                       to.g + (bind.value.g - from.g) * w,
                       to.b + (bind.value.b - from.b) * w,
                       to.a + (bind.value.a - from.a) * w);
          any = true;
        }
        for (const auto &bind : vrm.expressions[e].textureTransforms) {
          if (bind.material != material.material)
            continue;
          const PhVector2f scale = (bind.scale - base.uvScale) * w;
          const PhVector2f offset = (bind.offset - base.uvOffset) * w;
          p.uvScale = p.uvScale + PhVector2f(bind.u ? scale.x() : 0.0f,
                                             bind.v ? scale.y() : 0.0f);
          p.uvOffset = p.uvOffset + PhVector2f(bind.u ? offset.x() : 0.0f,
                                               bind.v ? offset.y() : 0.0f);
          any = true;
        }
      }
      if (!any) {
        if (material.shows)
          draw(material, false);
        continue;
      }
      if (!material.own) {
        material.own = material.shared->copy();
        material.ownOutline =
            std::make_shared<PhVrmMToonOutlineMaterial3dResource>();
        material.ownOutline->setSurface(
            PhRef<PhVrmMToonMaterial3dResource>(material.own));
      }
      material.own->edit([&](Parameters &own) { own = p; }, nullptr);
      if (!material.shows)
        draw(material, true);
    }
  }
  void find(PhNode3d &root, const PhVrmContainer3dResource &container,
            const std::shared_ptr<const PhVrmModel> &vrm) {
    letGo();
    foundFor = vrm;
    binds.resize(vrm->expressions.size());
    for (size_t e = 0; e < vrm->expressions.size(); ++e)
      for (const auto &bind : vrm->expressions[e].morphs) {
        const std::string path = container.getNodePathOf(bind.node);
        PhNode3d *node = path.empty() ? nullptr : root.findByPath(path);
        if (!node)
          continue;
        for (PhNode3d *drawn : drawnAt(*node)) {
          std::string target = targetName(*drawn, bind.index);
          if (target.empty())
            continue;
          binds[e].push_back(
              {PhRef<PhNode3d>(drawn), std::move(target), bind.weight});
          if (std::ranges::none_of(driven, [&](const PhRef<PhNode3d> &n) {
                return n.get() == drawn;
              }))
            driven.emplace_back(drawn);
        }
      }
    findMaterials(root, container, *vrm);
  }
};

PhVrmExpressionsComponent3d::PhVrmExpressionsComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhVrmExpressionsComponent3d::~PhVrmExpressionsComponent3d() = default;

namespace {

std::shared_ptr<const PhVrmModel> vrmOf(const PhNode3d *node) {
  auto *component = node ? node->getComponent<PhVrmComponent3d>() : nullptr;
  return component ? component->getVrm() : nullptr;
}

} // namespace

std::map<std::string, double> PhVrmExpressionsComponent3d::getWeights() const {
  std::map<std::string, double> out;
  if (const auto vrm = vrmOf(getNode()))
    for (const auto &expression : vrm->expressions)
      out[expression.name] = 0.0;
  for (const auto &[name, weight] : _impl->weights)
    out[name] = weight;
  return out;
}

void PhVrmExpressionsComponent3d::setWeights(
    const std::map<std::string, double> &weights) {
  _impl->weights.clear();
  // Only what shows: a full list of zeros is no face.
  for (const auto &[name, weight] : weights)
    if (weight != 0.0)
      _impl->weights[name] = std::clamp(weight, 0.0, 1.0);
  notifyPropertyChanged("weights");
}

double PhVrmExpressionsComponent3d::getExpressionWeight(
    const std::string &name) const {
  const auto it = _impl->weights.find(name);
  return it == _impl->weights.end() ? 0.0 : it->second;
}

void PhVrmExpressionsComponent3d::setExpressionWeight(const std::string &name,
                                                      double weight) {
  auto weights = _impl->weights;
  weights[name] = weight;
  setWeights(weights);
}

PhRef<PhSensorSourceResource> PhVrmExpressionsComponent3d::getDevice() const {
  return _impl->device.shared();
}

void PhVrmExpressionsComponent3d::setDevice(
    PhRef<PhSensorSourceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device = device.shared();
  notifyPropertyChanged("device");
}

const std::string &PhVrmExpressionsComponent3d::getSensor() const {
  return _impl->sensor;
}

void PhVrmExpressionsComponent3d::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return;
  _impl->sensor = name;
  notifyPropertyChanged("sensor");
}

std::string PhVrmExpressionsComponent3d::getSensorListStr() const {
  auto *device = _impl->device.get();
  return device ? device->getSensorListStr(PhExpressionFrame::kKind)
                : std::string();
}

std::map<std::string, std::string>
PhVrmExpressionsComponent3d::getTargets() const {
  return _impl->targets;
}

void PhVrmExpressionsComponent3d::setTargets(
    const std::map<std::string, std::string> &targets) {
  _impl->targets = targets;
  notifyPropertyChanged("targets");
}

double PhVrmExpressionsComponent3d::getDeviceWeight() const {
  return _impl->deviceWeight;
}

void PhVrmExpressionsComponent3d::setDeviceWeight(double weight) {
  _impl->deviceWeight = std::clamp(weight, 0.0, 1.0);
  notifyPropertyChanged("deviceWeight");
}

std::map<std::string, double> PhVrmExpressionsComponent3d::getShown() const {
  std::map<std::string, double> out;
  const auto &vrm = _impl->foundFor;
  if (!vrm)
    return out;
  for (size_t e = 0; e < vrm->expressions.size() && e < _impl->shown.size();
       ++e)
    out[vrm->expressions[e].name] = _impl->shown[e];
  return out;
}

PhDiagnostic PhVrmExpressionsComponent3d::getStatus() const {
  return _impl->status.get();
}

void PhVrmExpressionsComponent3d::setLookWeights(
    std::map<std::string, float> weights) {
  _impl->look = std::move(weights);
}

bool PhVrmExpressionsComponent3d::hasLiveContent() const {
  return _impl->device.get() != nullptr;
}

void PhVrmExpressionsComponent3d::lateUpdateContent() { show(); }

void PhVrmExpressionsComponent3d::show() {
  Impl &impl = *_impl;
  PhNode3d *root = getNode();
  auto *component = root ? root->getComponent<PhVrmComponent3d>() : nullptr;
  auto *container = component ? component->getModel().get() : nullptr;
  const auto vrm = container ? container->getVrm() : nullptr;
  if (!vrm) {
    impl.letGo();
    impl.status.error("No VRM here: this goes on a VRM avatar's root.");
    return;
  }
  // The look expressions are this step's: the look-at works them out first.
  if (auto *lookAt = root->getComponent<PhVrmLookAtComponent3d>())
    lookAt->look();
  if (impl.foundFor != vrm || !impl.stillThere())
    impl.find(*root, *container, vrm);

  const auto &expressions = vrm->expressions;
  const auto indexOf = [&](std::string_view name) -> int {
    for (size_t e = 0; e < expressions.size(); ++e)
      if (sameButCase(expressions[e].name, name))
        return static_cast<int>(e);
    return -1;
  };
  std::vector<float> asked(expressions.size(), 0.0f);
  for (const auto &[name, weight] : impl.weights)
    if (const int e = indexOf(name); e >= 0)
      asked[static_cast<size_t>(e)] = static_cast<float>(weight);

  // The device's, over the weights set, for the expressions it names.
  std::string from = "no device";
  if (auto *device = impl.device.get()) {
    auto sensor = device->find<PhExpressionSensor>(impl.sensor);
    auto frame = sensor ? sensor->latest() : nullptr;
    if (!sensor)
      from = "the device has no Expressions sensor";
    else if (!frame)
      from = "waiting for the device";
    else {
      std::vector<float> driven(expressions.size(), -1.0f);
      size_t matched = 0;
      for (const auto &[name, value] : frame->weights) {
        int e = -1;
        if (const auto mapped = impl.targets.find(name);
            mapped != impl.targets.end()) {
          if (mapped->second.empty())
            continue; // left out on purpose
          e = indexOf(mapped->second);
        } else if ((e = indexOf(name)) < 0) {
          if (const std::string alias = phVrmExpressionAlias(name);
              !alias.empty())
            e = indexOf(alias);
        }
        if (e < 0)
          continue;
        ++matched;
        // Several names for one expression (a smile's two sides): the most.
        float &to = driven[static_cast<size_t>(e)];
        to = std::max(to, value * static_cast<float>(impl.deviceWeight));
      }
      for (size_t e = 0; e < expressions.size(); ++e)
        if (driven[e] >= 0.0f)
          asked[e] = driven[e];
      from = std::format("{} of the device's {} on them", matched,
                         frame->weights.size());
    }
  }
  for (const auto &[name, weight] : impl.look)
    if (const int e = indexOf(name); e >= 0)
      asked[static_cast<size_t>(e)] = weight;

  impl.shown = phVrmMixExpressions(*vrm, asked);

  // Every blend shape an expression moves, those not showing at 0, so one
  // that stops showing goes back.
  std::unordered_map<PhNode3d *, std::map<std::string, double>> live;
  for (size_t e = 0; e < expressions.size(); ++e)
    for (const Bind &bind : impl.binds[e])
      if (auto *node = bind.node.get()) {
        double &weight = live[node][bind.target];
        weight += impl.shown[e] * bind.weight;
      }
  for (auto &[node, weights] : live)
    if (auto *morphs = node->getComponent<PhMorphTargetsComponent3d>())
      morphs->setLiveWeights(std::move(weights));
  impl.tint(*vrm);

  const std::string message =
      std::format("{} expressions, {}.", expressions.size(), from);
  if (impl.untinted > 0)
    impl.status.warning(
        message + std::format(" {} materials an expression changes are not "
                              "MToon, and are left as they are.",
                              impl.untinted));
  else
    impl.status.ok(message);
}

void PhVrmExpressionsComponent3d::onUnload() {
  _impl->letGo();
  PhComponent3d::onUnload();
}

void PhVrmExpressionsComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->letGo();
}

PH_REGISTRATION {
  PhType<PhVrmExpressionsComponent3d>("VrmExpressionsComponent3d")
      .module("VRM")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .type_meta(PhMeta::RequiresComponents, "VrmComponent3d")
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::Description,
                 "Shows a VRM avatar's expressions on its blend shapes: the "
                 "weights set, a device's expressions over them, and the look "
                 "expressions over those.")
      .property("weights", &PhVrmExpressionsComponent3d::getWeights,
                &PhVrmExpressionsComponent3d::setWeights)
      .meta(PhMeta::Description,
            "Every expression of the avatar and how far it shows, 0 to 1: the "
            "face it makes with no device.")
      .method("getExpressionWeight",
              &PhVrmExpressionsComponent3d::getExpressionWeight)
      .params({"name"})
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description, "How far the expression is set to show.")
      .method("setExpressionWeight",
              &PhVrmExpressionsComponent3d::setExpressionWeight)
      .params({"name", "weight"})
      .meta(PhMeta::Description, "Sets how far the expression shows, 0 to 1.")
      .property("device", &PhVrmExpressionsComponent3d::getDevice,
                &PhVrmExpressionsComponent3d::setDevice)
      .meta(PhMeta::Description,
            "The device whose expressions the avatar makes: a face tracker, a "
            "VMC performer app.")
      .method("getSensorListStr",
              &PhVrmExpressionsComponent3d::getSensorListStr)
      .property(
          "sensor",
          [](const PhVrmExpressionsComponent3d &c) { return c.getSensor(); },
          [](PhVrmExpressionsComponent3d &c, const std::string &v) {
            c.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "The device's Expressions sensor. Empty: its first.")
      .property("targets", &PhVrmExpressionsComponent3d::getTargets,
                &PhVrmExpressionsComponent3d::setTargets)
      .meta(PhMeta::Description,
            "A device's expression to the avatar's, where the names do not "
            "say: \"browInnerUp\" -> \"sad\". An empty one leaves the "
            "device's out.")
      .property("deviceWeight", &PhVrmExpressionsComponent3d::getDeviceWeight,
                &PhVrmExpressionsComponent3d::setDeviceWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description, "How much of the device's expressions shows.")
      .readonly_property("shown", &PhVrmExpressionsComponent3d::getShown)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "What each expression shows now, everything mixed and overridden.")
      .readonly_property("status", &PhVrmExpressionsComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
