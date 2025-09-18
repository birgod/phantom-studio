#include "PhClassDB.hpp"
#include "PhClass.hpp"

ClassDB &ClassDB::getInstance() {
  static ClassDB instance;
  return instance;
}

std::unique_ptr<PhClass> ClassDB::create(const std::string &name) const {
  auto it = _classes.find(name);
  if (it != _classes.end()) {
    return it->second->factory();
  }
  return nullptr;
}

const PhClassInfo *ClassDB::getClassInfo(const std::string &name) const {
  auto it = _classes.find(name);
  if (it != _classes.end()) {
    return it->second;
  }
  return nullptr;
}

std::vector<std::string> ClassDB::getClassNames() const {
  std::vector<std::string> names;
  names.reserve(_classes.size());

  for (const auto &[name, info] : _classes) {
    names.push_back(name);
  }

  return names;
}
