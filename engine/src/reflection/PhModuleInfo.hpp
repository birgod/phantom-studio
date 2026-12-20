#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhConstantInfo.hpp"
#include "reflection/PhMetadataHolder.hpp"
#include "reflection/PhMethodInfo.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhTypeInfo;

// A namespace in reflection: the home for things that do not belong to a type.
//
// Without this there is nowhere to put a constant or a free function, so
// anything not written as a class member is invisible to scripting and to the
// editor. Modules are named with dots ("Scene.Graph") and nest accordingly.
//
// Free functions are plain PhMethodInfo with isStatic() == true, so every
// binding layer describes, argument-matches and calls them with the code it
// already has for methods.
class PH_API PhModuleInfo : public PhMetadataHolder {
public:
  explicit PhModuleInfo(std::string_view name);
  ~PhModuleInfo();

  PhModuleInfo(const PhModuleInfo &) = delete;
  PhModuleInfo &operator=(const PhModuleInfo &) = delete;

  // Fully qualified, dot separated. Empty for the root module.
  const std::string &name() const;
  // Last dot-separated segment; empty for the root module.
  const std::string &shortName() const;

  PhModuleInfo *parent() const;
  void setParent(PhModuleInfo *parent);
  void addSubmodule(PhModuleInfo *module);
  void removeSubmodule(PhModuleInfo *module);
  const std::vector<PhModuleInfo *> &submodules() const;

  void addConstant(PhConstantInfo &&constant);
  PhConstantInfo *findConstant(std::string_view name) const;
  const std::vector<PhConstantInfo> &constants() const;

  void addFunction(PhMethodInfo &&function);
  PhMethodInfo *findFunction(std::string_view name) const;
  const std::vector<PhMethodInfo> &functions() const;

  // Types declared to belong here. The module does not own them (the type
  // registry does), but it does set their owning-module back-pointer, so this
  // is the one place membership is established from either direction.
  void addType(PhTypeInfo *type);
  void removeType(PhTypeInfo *type);
  const std::vector<PhTypeInfo *> &types() const;

  // What a plugin's blocks put here, for when its code goes.
  void removeMembersOf(std::string_view owner);
  // Nothing declared in it, nor below it.
  bool isEmpty() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
