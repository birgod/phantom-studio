#include "PhAnimationBinding.hpp"
#include "PhObject.hpp"
#include "PhPropertyEditSession.hpp"
#include "PhReflection.hpp"
#include "PhScene.hpp"
#include "PhVariant.hpp"

void PhAnimationBinding::setObjectId(std::string id) {
  if (id == _objectId)
    return;
  _objectId = std::move(id);
  _resolved.reset();
}

std::string_view PhAnimationBinding::nodePath() const {
  const size_t colon = _path.rfind(':');
  return colon == std::string::npos ? std::string_view{}
                                    : std::string_view(_path).substr(0, colon);
}

std::string_view PhAnimationBinding::property() const {
  const size_t colon = _path.rfind(':');
  return colon == std::string::npos ? std::string_view(_path)
                                    : std::string_view(_path).substr(colon + 1);
}

void PhAnimationBinding::resolve(PhScene *scene,
                                 const PhAnimationNodeFinder &findNode) {
  if (_resolved.isValid())
    return;
  if (_objectId.empty() && findNode && _path.find(':') != std::string::npos) {
    if (auto *obj = findNode(std::string(nodePath())))
      _resolved = obj->makeWeakRef<PhObject>();
    else
      _resolved.reset();
    return;
  }
  if (!scene || _objectId.empty()) {
    _resolved.reset();
    return;
  }
  if (auto *obj = scene->findObjectById(_objectId))
    _resolved = obj->makeWeakRef<PhObject>();
  else
    _resolved.reset();
}

void PhAnimationBinding::apply(const PhVariant &value) const {
  if (auto *obj = _resolved.get())
    PhPropertyEditSession::applyDirect(obj, std::string(property()), value);
}

PH_REGISTRATION {
  PhType<PhAnimationBinding>("AnimationBinding")
      .module("Animation")
      .constructor<>()
      .property("path", &PhAnimationBinding::path, &PhAnimationBinding::setPath)
      .property("objectId", &PhAnimationBinding::objectId,
                &PhAnimationBinding::setObjectId);
}
