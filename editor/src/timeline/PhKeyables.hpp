#pragma once

#include <reflection/PhVariant.hpp>

#include <QVariantList>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class PhObject;
class PhPropertyInfo;

// What a key can be set on, of any object: what the Timeline panel offers to
// animate, and what it is keyed as.
namespace PhKeyables {

// A property of `obj`, its type's own or a base's; null when it has none.
const PhPropertyInfo *propertyOf(const PhObject &obj, const std::string &name);

// The properties of `obj` a key can be set on, its type's own first and then
// each base's: writable, a row the panel shows, and of a type an animation
// adapter takes (a vector, a colour, a rotation, a flag) or a plain number. The
// values its graph declares are offered one by one.
QVariantList animatableOf(PhObject *obj);

// What a key at `path` takes: the type it is keyed as, and the value now.
std::optional<std::pair<std::string, PhVariant>>
keyableAt(PhObject &obj, const std::string &path);

// What an edit of `property` that had the value `before` changed of what can be
// keyed: the property itself, or each of the values in it that is another now.
struct Change {
  std::string path;
  std::string typeName;
  PhVariant before; // not valid where that is not known
  PhVariant now;
};
std::vector<Change> changesOf(PhObject &obj, const std::string &property,
                              const PhVariant &before);

} // namespace PhKeyables
