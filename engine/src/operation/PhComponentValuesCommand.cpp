#include "PhComponentValuesCommand.hpp"
#include "PhComponent2d.hpp"
#include "PhComponent3d.hpp"
#include "PhComponentClipboard.hpp"
#include "PhPropertyEditSession.hpp"
#include "PhReflection.hpp"
#include "PhReflectionArchive.hpp"
#include "PhTypeChain.hpp"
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
    if (auto sp = v.getObjectRef())
      return static_cast<PhObject *>(sp.get())->getId();
    if (v.isRawRef() && v.getRawPtr())
      return static_cast<PhObject *>(v.getRawPtr())->getId();
    return {};
  };
  r.resolve = [](const std::string &, PhTypeInfo *) { return PhVariant(); };
  return r;
}

// A new instance of `type`, kept alive by the variant.
PhObject *freshInstance(PhTypeInfo *type, PhVariant &holder) {
  if (!type || type->getConstructorCount() == 0)
    return nullptr;
  holder = type->create();
  auto object = holder.getObjectRef();
  PhTypeInfo *made = PhTypeRegistry::getType(&holder.getTypeInfo());
  if (!object || !made)
    return nullptr;
  return static_cast<PhObject *>(PhTypeChain::upcast(
      made, PhTypeRegistry::getType<PhObject>(), object.get()));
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
  if (auto *so = dynamic_cast<PhSceneObject *>(target);
      so && so->isLockedInHierarchy())
    return;
  // Compared as the source's type: a scripted component whose class a fresh
  // instance could not take still has its native values to go back to.
  PhTypeInfo *type = target->getTypeInfo();
  PhTypeInfo *sourceType = source.getTypeInfo();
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
    if (!value.isValid())
      continue;
    _edits.push_back(
        std::make_unique<PhSetPropertyCommand>(target, key, std::move(value)));
  }
}

void PhComponentValuesCommand::execute() {
  for (auto &edit : _edits)
    edit->execute();
}

void PhComponentValuesCommand::undo() {
  for (auto it = _edits.rbegin(); it != _edits.rend(); ++it)
    (*it)->undo();
}

PhResetComponentCommand::PhResetComponentCommand(PhObject *component)
    : PhComponentValuesCommand(component, "Reset Component") {
  if (!component)
    return;
  PhVariant holder;
  if (PhObject *fresh = freshInstance(component->getTypeInfo(), holder))
    takeValuesFrom(*fresh);
}

PhPasteComponentValuesCommand::PhPasteComponentValuesCommand(
    PhObject *component, std::string copy)
    : PhComponentValuesCommand(component, "Paste Component Values") {
  if (!component)
    return;
  auto copied = phReadCopiedComponent(copy);
  PhTypeInfo *type = component->getTypeInfo();
  if (!copied || !type || copied->typeName != type->getName())
    return;
  std::shared_ptr<PhObject> source;
  if (dynamic_cast<PhComponent3d *>(component))
    source = phPasteComponent3d(copy);
  else if (dynamic_cast<PhComponent2d *>(component))
    source = phPasteComponent2d(copy);
  if (source)
    takeValuesFrom(*source);
}

PH_REGISTRATION {
  PhType<PhResetComponentCommand>("ResetComponentCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhObject *>()
      .params({"component"});

  PhType<PhPasteComponentValuesCommand>("PasteComponentValuesCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .constructor<PhObject *, std::string>()
      .params({"component", "copy"});
}
