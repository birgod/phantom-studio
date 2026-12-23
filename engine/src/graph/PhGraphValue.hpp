#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "serialization/PhArchive.hpp"

#include <optional>
#include <string>
#include <string_view>

// What a "json" pin carries: null, a truth value, a number, text, a list or an
// object -- the last two a std::vector<PhVariant> and a std::map<std::string,
// PhVariant>, which every script language reads and writes as its own. A value
// on a wire is shared by everything it reaches, so nobody changes one in
// place.

// Whether it is a list or an object, or channels (PhChannels), which are one.
PH_API bool phIsStructured(const PhVariant &value);

// JSON text as a value; nothing when it is not JSON.
PH_API std::optional<PhVariant> phValueFromJson(std::string_view json);
// The value as a document. Nothing on a pin is null.
PH_API PhArchive phValueToArchive(const PhVariant &value);
// The value as a person reads it: text as it is, a whole number without a
// decimal point, a list or an object as its JSON, nothing as "".
PH_API std::string phValueText(const PhVariant &value);
// The value as JSON text: a text quoted, nothing as null.
PH_API std::string phValueJson(const PhVariant &value);

// The value as an input of that type reads it, where the two write the same
// thing in different ways: channels as an object to a json pin and as a tensor
// to a tensor pin, what is several numbers as its first to a number pin, a list
// as its JSON to a text pin, a point cloud on the GPU to a points pin. Any
// other is given as it is.
PH_API PhVariant phValueForPin(const PhVariant &value,
                               std::string_view dataType);

// The value at `path` in it: "rows[0].zone", "0.zone",
// "choices[0].message.content". Keys are separated by dots, a list's element
// is [n] or a number between dots; a leading "$" is allowed and an empty path
// is the whole. Text is read as JSON when there is a path to follow. Nothing
// when the path leads nowhere.
PH_API std::optional<PhVariant> phValueAt(const PhVariant &value,
                                          std::string_view path);
// The same value with `member` at the path: in place of what is there, or as a
// new member of an object. Objects the path goes through that are not there
// are made, and an index one past the end of a list adds to it. Nothing when
// the path leads into what is neither an object nor a list.
PH_API std::optional<PhVariant>
phValueWith(const PhVariant &value, std::string_view path, PhVariant member);
// Without what is at the path; nothing when there is nothing.
PH_API std::optional<PhVariant> phValueWithout(const PhVariant &value,
                                               std::string_view path);
