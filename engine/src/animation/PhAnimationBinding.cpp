#include "animation/PhAnimationBinding.hpp"

#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhObject.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/PhScene.hpp"

void PhAnimationBinding::setObjectId(std::string id) {
  if (id == _objectId)
    return;
  _objectId = std::move(id);
  _resolved.reset();
}

namespace {

// Where the node part ends: the first colon before any bracket (a map's key
// may hold a colon; a node's name never does).
size_t colonOf(std::string_view path) {
  const size_t colon = path.find(':');
  return colon < path.find('[') ? colon : std::string_view::npos;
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
  if (auto *obj = scene->findObjectById(_objectId))
    _resolved = obj;
  else
    _resolved.reset();
}

void PhAnimationBinding::apply(const PhVariant &value) const {
  auto *obj = _resolved.get();
  if (!obj)
    return;
  const std::string name(property());
  const std::string_view entry = key();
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

PH_REGISTRATION {
  PhType<PhAnimationBinding>("AnimationBinding")
      .module("Animation")
      .constructor<>()
      .property("path", &PhAnimationBinding::path, &PhAnimationBinding::setPath)
      .property("objectId", &PhAnimationBinding::objectId,
                &PhAnimationBinding::setObjectId);
}
