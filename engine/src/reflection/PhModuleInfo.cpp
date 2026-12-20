#include "reflection/PhModuleInfo.hpp"

#include "reflection/PhRegistrationBlock.hpp"
#include "reflection/PhStringMap.hpp"
#include "reflection/PhTypeInfo.hpp"

#include <algorithm>

namespace {

// Constants or functions by name, each with whose block declared it.
template <typename Info> struct Members {
  std::vector<Info> items;
  std::vector<std::string> owners;
  // Name -> position, as PhTypeInfo does for its members.
  PhStringMap<size_t> byName;

  void add(Info &&item) {
    items.push_back(std::move(item));
    owners.push_back(PhRegistrationBlock::currentOwner());
    byName[items.back().name()] = items.size() - 1;
  }
  Info *find(std::string_view name) {
    const auto it = byName.find(name);
    return it != byName.end() ? &items[it->second] : nullptr;
  }
  void removeOf(std::string_view owner) {
    Members kept;
    for (size_t i = 0; i < items.size(); ++i) {
      if (owners[i] == owner)
        continue;
      kept.byName[items[i].name()] = kept.items.size();
      kept.items.push_back(std::move(items[i]));
      kept.owners.push_back(std::move(owners[i]));
    }
    *this = std::move(kept);
  }
};

} // namespace

struct PhModuleInfo::Impl {
  std::string name;
  std::string shortName;
  PhModuleInfo *parent = nullptr;
  std::vector<PhModuleInfo *> submodules;

  Members<PhConstantInfo> constants;
  Members<PhMethodInfo> functions;
  std::vector<PhTypeInfo *> types;
};

PhModuleInfo::PhModuleInfo(std::string_view name)
    : _impl(std::make_unique<Impl>()) {
  _impl->name = name;
  const size_t dot = _impl->name.rfind('.');
  _impl->shortName =
      dot == std::string::npos ? _impl->name : _impl->name.substr(dot + 1);
}

PhModuleInfo::~PhModuleInfo() = default;

const std::string &PhModuleInfo::name() const { return _impl->name; }
const std::string &PhModuleInfo::shortName() const { return _impl->shortName; }

PhModuleInfo *PhModuleInfo::parent() const { return _impl->parent; }
void PhModuleInfo::setParent(PhModuleInfo *parent) { _impl->parent = parent; }

void PhModuleInfo::addSubmodule(PhModuleInfo *module) {
  if (module &&
      std::ranges::find(_impl->submodules, module) == _impl->submodules.end()) {
    _impl->submodules.push_back(module);
  }
}

void PhModuleInfo::removeSubmodule(PhModuleInfo *module) {
  std::erase(_impl->submodules, module);
}

const std::vector<PhModuleInfo *> &PhModuleInfo::submodules() const {
  return _impl->submodules;
}

void PhModuleInfo::addConstant(PhConstantInfo &&constant) {
  _impl->constants.add(std::move(constant));
}

PhConstantInfo *PhModuleInfo::findConstant(std::string_view name) const {
  return _impl->constants.find(name);
}

const std::vector<PhConstantInfo> &PhModuleInfo::constants() const {
  return _impl->constants.items;
}

void PhModuleInfo::addFunction(PhMethodInfo &&function) {
  _impl->functions.add(std::move(function));
}

PhMethodInfo *PhModuleInfo::findFunction(std::string_view name) const {
  return _impl->functions.find(name);
}

const std::vector<PhMethodInfo> &PhModuleInfo::functions() const {
  return _impl->functions.items;
}

void PhModuleInfo::addType(PhTypeInfo *type) {
  if (!type)
    return;
  if (std::ranges::find(_impl->types, type) == _impl->types.end())
    _impl->types.push_back(type);
  type->setModuleInternal(this);
}

void PhModuleInfo::removeType(PhTypeInfo *type) {
  if (std::erase(_impl->types, type))
    type->setModuleInternal(nullptr);
}

const std::vector<PhTypeInfo *> &PhModuleInfo::types() const {
  return _impl->types;
}

void PhModuleInfo::removeMembersOf(std::string_view owner) {
  _impl->constants.removeOf(owner);
  _impl->functions.removeOf(owner);
  std::erase_if(_impl->types,
                [&](const PhTypeInfo *type) { return type->owner() == owner; });
}

bool PhModuleInfo::isEmpty() const {
  return _impl->constants.items.empty() && _impl->functions.items.empty() &&
         _impl->types.empty() && _impl->submodules.empty();
}
