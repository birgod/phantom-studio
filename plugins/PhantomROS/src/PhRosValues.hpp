#pragma once

#include <reflection/PhVariant.hpp>
#include "PhRosBackend.hpp"

#include <string>

// A message's values (PhRosValue) and what a graph carries: JSON text for a
// whole message, a plain pin value for one field of it. A field is named by a
// path through the message: "linear.x", "header.frame_id",
// "poses[0].position.z".
namespace PhRosValues {

// Compact unless `pretty`; fields in the message definition's order.
std::string toJson(const PhRosValue &value, bool pretty = false);
// False with `error` for text that is not JSON.
bool fromJson(const std::string &text, PhRosValue &out, std::string &error);

// The field at `path`, or null when the message has none there.
const PhRosValue *find(const PhRosValue &value, const std::string &path);
// Puts `field` at `path`, making the objects and growing the arrays on the
// way. False with `error` for a path that does not read as one.
bool assign(PhRosValue &value, const std::string &path, PhRosValue field,
            std::string &error);

// A field as a pin carries it: a number, a flag, text -- and anything with
// parts as its JSON.
PhVariant toVariant(const PhRosValue &value);
// A pin's value as a field: numbers and flags as they are, text as text.
PhRosValue fromVariant(const PhVariant &value);

} // namespace PhRosValues
