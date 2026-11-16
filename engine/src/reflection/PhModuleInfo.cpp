#include "reflection/PhModuleInfo.hpp"

#include "reflection/PhStringMap.hpp"
#include "reflection/PhTypeInfo.hpp"

#include <algorithm>

struct PhModuleInfo::Impl {
  std::string name;
  std::string shortName;
  PhModuleInfo *parent = nullptr;
  std::vector<PhModuleInfo *> submodules;

  std::vector<PhConstantInfo> constants;
  std::vector<PhMethodInfo> functions;
  std::vector<PhTypeInfo *> types;

  // Name -> position, as PhTypeInfo does for its members.
  PhStringMap<size_t> constantMap;
  PhStringMap<size_t> functionMap;
};

PhModuleInfo::PhModuleInfo(std::string_view name)
    : _impl(std::make_unique<Impl>()) {
  _impl->name = name;
  const size_t dot = _impl->name.rfind('.');
  _impl->shortName =
      dot == std::string::npos ? _impl->name : _impl->name.substr(dot + 1);
}

PhModuleInfo::~PhModuleInfo() = default;

const std::string &PhModuleInfo::getName() const { return _impl->name; }
const std::string &PhModuleInfo::getShortName() const {
  return _impl->shortName;
}

PhModuleInfo *PhModuleInfo::getParent() const { return _impl->parent; }
void PhModuleInfo::setParent(PhModuleInfo *parent) { _impl->parent = parent; }

void PhModuleInfo::addSubmodule(PhModuleInfo *module) {
  if (module &&
      std::ranges::find(_impl->submodules, module) == _impl->submodules.end()) {
    _impl->submodules.push_back(module);
  }
}

const std::vector<PhModuleInfo *> &PhModuleInfo::getSubmodules() const {
  return _impl->submodules;
}

void PhModuleInfo::addConstant(PhConstantInfo &&constant) {
  _impl->constants.push_back(std::move(constant));
  _impl->constantMap[_impl->constants.back().getName()] =
      _impl->constants.size() - 1;
}

PhConstantInfo *PhModuleInfo::getConstant(std::string_view name) const {
  auto it = _impl->constantMap.find(name);
  return it != _impl->constantMap.end() ? &_impl->constants[it->second]
                                        : nullptr;
}

const std::vector<PhConstantInfo> &PhModuleInfo::getConstants() const {
  return _impl->constants;
}

void PhModuleInfo::addFunction(PhMethodInfo &&function) {
  _impl->functions.push_back(std::move(function));
  _impl->functionMap[_impl->functions.back().getName()] =
      _impl->functions.size() - 1;
}

PhMethodInfo *PhModuleInfo::getFunction(std::string_view name) const {
  auto it = _impl->functionMap.find(name);
  return it != _impl->functionMap.end() ? &_impl->functions[it->second]
                                        : nullptr;
}

const std::vector<PhMethodInfo> &PhModuleInfo::getFunctions() const {
  return _impl->functions;
}

void PhModuleInfo::addType(PhTypeInfo *type) {
  if (!type)
    return;
  if (std::ranges::find(_impl->types, type) == _impl->types.end())
    _impl->types.push_back(type);
  type->setModuleInternal(this);
}

void PhModuleInfo::removeType(PhTypeInfo *type) {
  if (!type)
    return;
  std::erase(_impl->types, type);
}

const std::vector<PhTypeInfo *> &PhModuleInfo::getTypes() const {
  return _impl->types;
}
