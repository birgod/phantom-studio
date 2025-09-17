#include "PhClassDB.hpp"
#include "PhObject.hpp"

ClassDB &ClassDB::getInstance() {
  static ClassDB instance;
  return instance;
}

void ClassDB::registerClass(PhClassInfo info) {
  _classes[info.name] = std::move(info);
}

std::unique_ptr<PhObject> ClassDB::create(const std::string &name) const {
  auto it = _classes.find(name);
  if (it != _classes.end()) {
    // If found, call the registered factory function to create a new instance.
    return it->second.factory();
  }
  // If the class name is not registered, return a null pointer.
  return nullptr;
}

const PhClassInfo *ClassDB::getClassInfo(const std::string &name) const {
  auto it = _classes.find(name);
  if (it != _classes.end()) {
    // If found, return a pointer to the stored ClassInfo.
    return &it->second;
  }
  // If the class name is not registered, return a null pointer.
  return nullptr;
}
