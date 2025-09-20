#include "PhClass.hpp"

// PhClass method implementations
void PhClass::setProperty(const std::string &name, const PhVariant &value) {
  const PhClassInfo *info = getClassInfo();
  while (info) {
    if (auto it = info->properties.find(name); it != info->properties.end()) {
      it->second.setter(this, value);
      return;
    }
    info = info->getBaseClassInfo ? info->getBaseClassInfo() : nullptr;
  }
}

PhVariant PhClass::getProperty(const std::string &name) const {
  const PhClassInfo *info = getClassInfo();
  while (info) {
    if (auto it = info->properties.find(name); it != info->properties.end()) {
      return it->second.getter(this);
    }
    info = info->getBaseClassInfo ? info->getBaseClassInfo() : nullptr;
  }
  return PhVariant();
}

PhVariant PhClass::invoke(const std::string &name,
                          const std::vector<PhVariant> &args) {
  const PhClassInfo *info = getClassInfo();
  while (info) {
    if (auto it = info->methods.find(name); it != info->methods.end()) {
      return it->second.invoker(this, args);
    }
    info = info->getBaseClassInfo ? info->getBaseClassInfo() : nullptr;
  }
  return PhVariant();
}
