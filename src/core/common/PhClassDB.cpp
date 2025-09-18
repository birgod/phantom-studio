#include "PhClassDB.hpp"
#include "PhClass.hpp"

PhClassDB &PhClassDB::getInstance() {
  static PhClassDB instance;
  return instance;
}

void PhClassDB::registerClass(const std::string &name, PhClassInfo *info) {
  _classes[name] = info;
}

const PhClassInfo *PhClassDB::getClassInfo(const std::string &name) const {
  auto it = _classes.find(name);
  if (it != _classes.end()) {
    return it->second;
  }
  return nullptr;
}

std::vector<std::string> PhClassDB::getClassNames() const {
  std::vector<std::string> names;
  names.reserve(_classes.size());

  for (const auto &[name, info] : _classes) {
    names.push_back(name);
  }

  return names;
}
