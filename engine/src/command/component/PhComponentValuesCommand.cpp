#include "command/component/PhComponentValuesCommand.hpp"

#include "command/property/PhPropertyEditSession.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhComponentClipboard.hpp"
#include "scene/PhPropertyClipboard.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace {

// What the component is, not what it holds.
constexpr std::array<std::string_view, 6> kIdentity = {
    "__type", "id", "name", "enabled", "locked", "script"};

bool isIdentity(std::string_view key) {
  return std::find(kIdentity.begin(), kIdentity.end(), key) != kIdentity.end();
}

// References compared by id; nothing is resolved.
PhArchiveRefResolver idsOnly() {
  PhArchiveRefResolver r;
  r.idOf = [](const PhVariant &v) -> std::string {
    if (auto sp = v.objectRef())
      return static_cast<PhObject *>(sp.get())->id();
    if (v.isRawRef() && v.rawPtr())
      return static_cast<PhObject *>(v.rawPtr())->id();
    return {};
  };
  r.resolve = [](const std::string &, PhTypeInfo *) { return PhVariant(); };
  return r;
}

} // namespace

PhComponentValuesCommand::PhComponentValuesCommand(PhObject *target,
                                                   std::string name)
    : _target(target), _name(std::move(name)) {}

void PhComponentValuesCommand::takeValuesFrom(PhObject &source) {
  PhObject *target = _target;
  _target = nullptr;
  if (!target)
    return;
  if (auto *so = dynamic_cast<PhNode *>(target);
      so && so->isLockedInHierarchy())
    return;
  // Compared as the source's type: a scripted component whose class a fresh
  // instance could not take still has its native values to go back to.
  PhTypeInfo *type = target->typeInfo();
  PhTypeInfo *sourceType = source.typeInfo();
  if (!type || !sourceType)
    return;
  if (type != sourceType) {
    if (!type->isDerivedFrom(sourceType))
      return;
    type = sourceType;
  }

  const PhArchiveRefResolver refs = idsOnly();
  const PhArchive now = PhReflectionArchive::save(target, type, &refs);
  const PhArchive want = PhReflectionArchive::save(&source, type, &refs);

  // In saved order -- the order a scene file sets them in -- and then what
  // only the target writes (a value the source leaves out as unset).
  std::vector<std::string> keys;
  for (const auto &[key, value] : want.members())
    keys.push_back(key);
  for (const auto &[key, value] : now.members())
    if (!want.has(key))
      keys.push_back(key);

  for (const auto &key : keys) {
    if (isIdentity(key))
      continue;
    const PhArchive *a = now.find(key);
    const PhArchive *b = want.find(key);
    if (a && b && *a == *b)
      continue;
    PhVariant value = PhPropertyEditSession::read(&source, key);
    // Having no expressions is as much a value as having some.
    if (!value.isValid() && key != "expressions")
      continue;
    _edits.push_back(
        std::make_unique<PhSetPropertyCommand>(target, key, std::move(value)));
  }
}

void PhComponentValuesCommand::execute() {
  for (auto &edit : _edits)
    edit->execute();
}

void PhComponentValuesCommand::forEachEdit(const EditVisitor &visit) const {
  for (const auto &edit : _edits)
    edit->forEachEdit(visit);
}

void PhComponentValuesCommand::undo() {
  for (auto it = _edits.rbegin(); it != _edits.rend(); ++it)
    (*it)->undo();
}

PhResetComponentCommand::PhResetComponentCommand(PhObject *component)
    : PhComponentValuesCommand(component, "Reset Component") {
  if (!component)
    return;
  if (auto fresh = phNewObjectOf(component->typeInfo())) {
    if (auto *made = dynamic_cast<PhComponent *>(fresh.get()))
      made->onMadeNew();
    takeValuesFrom(*fresh);
  }
}

PhPasteComponentValuesCommand::PhPasteComponentValuesCommand(
    PhObject *component, std::string copy)
    : PhComponentValuesCommand(component, "Paste Component Values") {
  if (!component)
    return;
  auto copied = phReadCopiedComponent(copy);
  PhTypeInfo *type = component->typeInfo();
  if (!copied || !type || copied->typeName != type->name())
    return;
  if (auto source = phPasteComponent(copy))
    takeValuesFrom(*source);
}

PH_REGISTRATION {
  PhType<PhResetComponentCommand>("ResetComponentCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Component")
      .base<PhCommand>()
      .constructor<PhObject *>()
      .params({"component"});

  PhType<PhPasteComponentValuesCommand>("PasteComponentValuesCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Component")
      .base<PhCommand>()
      .constructor<PhObject *, std::string>()
      .params({"component", "copy"});
}
