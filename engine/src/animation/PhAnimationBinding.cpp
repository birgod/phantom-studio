#include "animation/PhAnimationBinding.hpp"

#include "animation/PhAnimationValueAdapter.hpp"
#include "asset/PhAssetServer.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhGradient.hpp"
#include "core/PhObject.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/control/PhVariablesResource.hpp"
#include "scene/PhScene.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <map>
#include <memory>
#include <utility>
#include <vector>

void PhAnimationBinding::setObjectId(std::string id) {
  if (id == _objectId)
    return;
  _objectId = std::move(id);
  _resolved.reset();
  _variables.reset();
  _lookedForAsset = false;
}

namespace {

// Where the node part ends: the first colon before any bracket (a map's key
// may hold a colon; a node's name never does).
size_t colonOf(std::string_view path) {
  const size_t colon = path.find(':');
  return colon < path.find('[') ? colon : std::string_view::npos;
}

// A sampled value as plain data has it: a vector or a colour is a list of its
// numbers, a gradient an object with its stops.
PhVariant plainOf(const PhVariant &value) {
  if (const auto gradient = value.getAs<PhGradient>())
    return gradient->toPlain();
  const PhTypeInfo *type = value.isNumeric() || value.isBool()
                               ? nullptr
                               : PhTypeRegistry::findType(&value.typeInfo());
  const auto *adapter =
      type ? PhAnimationAdapterRegistry::find(type->name()) : nullptr;
  if (!adapter || adapter->isWhole())
    return value;
  const std::vector<double> numbers = adapter->numbersOf(value);
  return PhVariant(
      std::make_shared<std::vector<PhVariant>>(numbers.begin(), numbers.end()));
}

} // namespace

std::string_view PhAnimationBinding::nodePath() const {
  const size_t colon = colonOf(_path);
  return colon == std::string::npos ? std::string_view{}
                                    : std::string_view(_path).substr(0, colon);
}

std::string_view PhAnimationBinding::property() const {
  const size_t colon = colonOf(_path);
  std::string_view rest = colon == std::string::npos
                              ? std::string_view(_path)
                              : std::string_view(_path).substr(colon + 1);
  return rest.substr(0, rest.find('['));
}

std::string_view PhAnimationBinding::key() const {
  const size_t colon = colonOf(_path);
  const std::string_view rest = colon == std::string::npos
                                    ? std::string_view(_path)
                                    : std::string_view(_path).substr(colon + 1);
  const size_t open = rest.find('[');
  if (open == std::string_view::npos || rest.back() != ']')
    return {};
  return rest.substr(open + 1, rest.size() - open - 2);
}

void PhAnimationBinding::resolve(PhScene *scene,
                                 const PhAnimationNodeFinder &findNode) {
  if (_resolved.isValid())
    return;
  if (_objectId.empty() && findNode && colonOf(_path) != std::string::npos) {
    if (auto *obj = findNode(std::string(nodePath())))
      _resolved = obj;
    else
      _resolved.reset();
    return;
  }
  if (!scene || _objectId.empty()) {
    _resolved.reset();
    return;
  }
  if (auto *obj = scene->findObjectById(_objectId)) {
    _resolved = obj;
    return;
  }
  _variables = PhVariablesResource::find(_objectId);
  if (!_variables && !std::exchange(_lookedForAsset, true)) {
    [[maybe_unused]] const PhVariant opened = PhAssetServer::resolveReference(
        _objectId, PhTypeRegistry::getType<PhVariablesResource>());
    _variables = PhVariablesResource::find(_objectId);
  }
  if (_variables)
    _resolved = _variables.get();
  else
    _resolved.reset();
}

void PhAnimationBinding::apply(const PhVariant &value) const {
  auto *obj = _resolved.get();
  if (!obj)
    return;
  const std::string name(property());
  const std::string_view entry = key();
  if (_variables && !entry.empty()) {
    // One of them, the others left to whoever sets them.
    const std::string variable(entry);
    const PhVariant wanted = _variables->accepted(variable, value);
    if (wanted.isValid() && (_variables->isFading(variable) ||
                             !PhReflectionArchive::valueEquals(
                                 _variables->value(variable), wanted)))
      _variables->animate(variable, wanted);
    return;
  }
  if (entry.empty()) {
    PhPropertyEditSession::applyDirect(obj, name, value);
    return;
  }
  // One entry of a map: the map as it is with that one changed.
  void *owner = obj;
  const PhPropertyInfo *prop =
      obj->typeInfo()->resolveProperty(name, obj, &owner);
  if (!prop)
    return;
  PhVariant map = prop->getValue(owner);
  // An object by name, whatever its values are. ⚠️ A copy is changed: whoever
  // read the property, an undo among them, holds the same map.
  using Members = std::map<std::string, PhVariant>;
  if (const auto held = map.getAs<Members>()) {
    auto members = std::make_shared<Members>(*held);
    (*members)[std::string(entry)] = plainOf(value);
    PhPropertyEditSession::applyDirect(obj, name,
                                       PhVariant(std::move(members)));
    return;
  }
  void *ptr = map.isRawRef()      ? map.rawPtr()
              : map.isObjectRef() ? map.objectRef().get()
                                  : nullptr;
  auto *type = ptr ? PhTypeRegistry::findType(&map.typeInfo()) : nullptr;
  if (!type || !type->isContainer() ||
      type->containerInfo()->type() != PhContainerType::Associative)
    return;
  if (type->containerInfo()->setValue(ptr, PhVariant(std::string(entry)),
                                      value))
    PhPropertyEditSession::applyDirect(obj, name, map);
}

PhVariant PhAnimationBinding::read() const {
  auto *obj = _resolved.get();
  if (!obj)
    return {};
  const std::string entry(key());
  if (_variables && !entry.empty())
    return _variables->value(entry);
  const PhVariant value =
      PhPropertyEditSession::read(obj, std::string(property()));
  if (entry.empty())
    return value;
  if (const auto members = value.getAs<std::map<std::string, PhVariant>>()) {
    const auto it = members->find(entry);
    return it == members->end() ? PhVariant() : it->second;
  }
  void *map = value.isRawRef()      ? value.rawPtr()
              : value.isObjectRef() ? value.objectRef().get()
                                    : nullptr;
  auto *type = map ? PhTypeRegistry::findType(&value.typeInfo()) : nullptr;
  if (!type || !type->isContainer() ||
      type->containerInfo()->type() != PhContainerType::Associative)
    return {};
  return type->containerInfo()->getValue(map, PhVariant(entry));
}

PH_REGISTRATION {
  PhType<PhAnimationBinding>("AnimationBinding")
      .module("Animation")
      .constructor<>()
      .property("path", &PhAnimationBinding::path, &PhAnimationBinding::setPath)
      .property("objectId", &PhAnimationBinding::objectId,
                &PhAnimationBinding::setObjectId);
}
