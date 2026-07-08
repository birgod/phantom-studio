#include "PhAnimationBinding.hpp"
#include "PhObject.hpp"
#include "PhReflection.hpp"
#include "PhScene.hpp"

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

PH_REGISTRATION {
  PhType<PhAnimationBinding>("PhAnimationBinding")
      .constructor<>()
      .property("objectId", &PhAnimationBinding::objectId,
                &PhAnimationBinding::setObjectId);
}
