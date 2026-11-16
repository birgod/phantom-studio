#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class PhObject;
class PhTypeInfo;

// Property values as a clipboard carries them, and the values a new object
// starts with: what a property row's menu (Reset to Default, Copy Value, Paste
// Value) and the transform card's Copy / Paste act through. Reflection only --
// no per-type code.

// A new object of `type`, as Add Component and Reset make one. Null when the
// type cannot be made.
PH_API std::shared_ptr<PhObject> phNewObjectOf(PhTypeInfo *type);

// What a new object of `object`'s type holds in `name` (dotted names reach
// into a value). Invalid when there is no such new object or property.
PH_API PhVariant phDefaultPropertyValue(const PhObject &object,
                                        const std::string &name);

// One property's value: plain text for what text says plainly -- a number, a
// truth value, a string, an enum's name, a reference's id -- so it pastes into
// any text field as well; a TOML table for the rest (a vector, a colour, a
// list). Empty when there is nothing to copy.
PH_API std::string phCopyPropertyValue(PhObject &object,
                                       const std::string &name);

// What pasting `text` into `name` writes. A table's value is read the way a
// scene file is, and is invalid when it does not fit the property. Plain text
// comes back as text: the edit reads it the way the property reads text
// (PhPropertyEditSession), and leaves the property alone when it cannot.
PH_API PhVariant phPastedPropertyValue(PhObject &object,
                                       const std::string &name,
                                       std::string_view text);

// Several properties as one table, named by `kind` so that a paste knows what
// it holds (a node's transform: "transform3d").
PH_API std::string phCopyProperties(PhObject &object,
                                    std::span<const std::string> names,
                                    std::string_view kind);
// The values a copy of `kind` sets, read for `object`'s type. Empty when
// `text` is not such a copy; a property that does not fit is left out.
PH_API std::vector<std::pair<std::string, PhVariant>>
phPastedProperties(PhObject &object, std::string_view text,
                   std::string_view kind);
// Whether `text` is a copy of `kind` (what a Paste menu entry is enabled by).
PH_API bool phIsPropertiesCopy(std::string_view text, std::string_view kind);
