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

void PhAnimationBinding::resolve(PhScene *scene) {
  if (_resolved.isValid())
    return;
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
    PhPropertyEditSession::applyDirect(obj, _path, value);
}

PH_REGISTRATION {
  PhType<PhAnimationBinding>("PhAnimationBinding")
      .module("Phantom.Animation")
      .constructor<>()
      .property("path", &PhAnimationBinding::path, &PhAnimationBinding::setPath)
      .property("objectId", &PhAnimationBinding::objectId,
                &PhAnimationBinding::setObjectId);
}
