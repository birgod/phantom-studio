#include "animation/PhPreviewValues.hpp"

#include "animation/PhAnimationValueAdapter.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhObject.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <memory>
#include <sstream>
#include <utility>

namespace {

const PhPropertyInfo *propertyOf(const PhObject &object,
                                 std::string_view name) {
  PhTypeInfo *type = object.typeInfo();
  return type ? type->resolveProperty(std::string(name), nullptr, nullptr)
              : nullptr;
}

// ⚠️ A getter may hand out the object's own value, which goes on changing: a
// copy, of all an animation can write.
PhVariant valueOf(PhObject &object, const std::string &name) {
  PhVariant value = PhPropertyEditSession::read(&object, name);
  const PhPropertyInfo *property = propertyOf(object, name);
  const auto *adapter =
      value.isValid() && property && property->type()
          ? PhAnimationAdapterRegistry::find(property->type()->name())
          : nullptr;
  return adapter && adapter != PhAnimationAdapterRegistry::scalarFallback()
             ? adapter->compose(adapter->numbersOf(value))
             : value;
}

} // namespace

std::vector<std::string> PhPreviewValues::namesOf(const PhObject &object,
                                                  std::string_view property) {
  // "position.x" is the position.
  property = property.substr(0, property.find('.'));
  std::vector<std::string> names;
  if (const PhPropertyInfo *info = propertyOf(object, property)) {
    std::istringstream saved(info->meta(PhMeta::SavedAs));
    for (std::string name; saved >> name;)
      names.push_back(name);
  }
  if (names.empty())
    names.emplace_back(property);
  return names;
}

void PhPreviewValues::hold(PhObject &object, std::string_view property) {
  if (!object.previewValues())
    object.setPreviewValues(std::make_shared<PhPreviewValues>());
  auto &own = object.previewValues()->_own;
  for (const std::string &name : namesOf(object, property))
    if (!own.contains(name))
      own.emplace(name, valueOf(object, name));
}

bool PhPreviewValues::holds(const PhObject &object, std::string_view property) {
  const PhPreviewValues *mine = object.previewValues();
  if (!mine)
    return false;
  for (const std::string &name : namesOf(object, property))
    if (mine->_own.contains(name))
      return true;
  return false;
}

void PhPreviewValues::letGo(PhObject &object, const std::string &name) {
  PhPreviewValues *mine = object.previewValues();
  if (!mine)
    return;
  const auto held = mine->_own.find(name);
  if (held == mine->_own.end())
    return;
  const PhVariant own = std::move(held->second);
  mine->_own.erase(held);
  if (mine->_own.empty())
    object.setPreviewValues(nullptr);
  PhPropertyEditSession::applyDirect(&object, name, own);
}

void PhPreviewValues::onItsOwn(PhObject &object,
                               const std::function<void()> &task) {
  PhPreviewValues *mine = object.previewValues();
  if (!mine) {
    task();
    return;
  }
  std::map<std::string, PhVariant> shown;
  for (const auto &[name, own] : mine->_own) {
    shown.emplace(name, valueOf(object, name));
    PhPropertyEditSession::applyDirect(&object, name, own);
  }
  task();
  for (auto &[name, own] : mine->_own)
    own = valueOf(object, name);
  for (const auto &[name, value] : shown)
    PhPropertyEditSession::applyDirect(&object, name, value);
}

PhVariant PhPreviewValues::own(PhObject &object, const std::string &property) {
  PhVariant value;
  onItsOwn(object, [&] { value = valueOf(object, property); });
  return value;
}

bool PhPreviewValues::setOwn(PhObject &object, const std::string &property,
                             const PhVariant &value) {
  bool wasSet = false;
  onItsOwn(object, [&] {
    wasSet = PhPropertyEditSession::applyDirect(&object, property, value);
  });
  return wasSet;
}

PhVariant PhPreviewValues::readAs(PhObject &object, const std::string &property,
                                  const PhVariant &value,
                                  const std::string &as) {
  std::map<std::string, PhVariant> now;
  for (const std::string &of : {property, as})
    for (const std::string &name : namesOf(object, of))
      now.emplace(name, valueOf(object, name));
  PhPropertyEditSession::applyDirect(&object, property, value);
  PhVariant read = valueOf(object, as);
  for (const auto &[name, each] : now)
    PhPropertyEditSession::applyDirect(&object, name, each);
  return read;
}

PhVariant PhPreviewValues::savedValue(const PhObject &object,
                                      const PhPropertyInfo &property,
                                      PhVariant current) {
  const PhPreviewValues *mine = object.previewValues();
  if (!mine)
    return current;
  const auto held = mine->_own.find(property.name());
  return held == mine->_own.end() ? current : held->second;
}
