#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

// Lists and objects as the nodes that work on them see them (PhGraphValue.hpp
// says what they are on a wire). What is made is always new: a value on a wire
// belongs to everything it reaches.

using PhValueList = std::vector<PhVariant>;
using PhValueObject = std::map<std::string, PhVariant>;

// The items of a value: a list's own, the numbers of a vector, a colour or
// channels, a text's when it is a JSON list, and anything else as the one item
// it is. Nothing has none.
PH_API PhValueList phItemsOf(const PhVariant &value);
// The members of an object, of channels, or of a text that is one in JSON. None
// of anything else.
PH_API PhValueObject phMembersOf(const PhVariant &value);

PH_API PhVariant phListValue(PhValueList items);
PH_API PhVariant phObjectValue(PhValueObject members);

// Whether they are the same value, whatever holds them: 1 and 1.0 are, 1 and
// "1" are not. Numbers, those of a vector too, may be `threshold` apart.
PH_API bool phSameValue(const PhVariant &a, const PhVariant &b,
                        double threshold = 0.0);
// Which comes first in a sorted list: numbers by size, then texts by their
// letters, then the rest, lists item by item, and nothing last.
PH_API std::weak_ordering phCompareValues(const PhVariant &a,
                                          const PhVariant &b);

// The place in `count` items an index means, one below 0 counting from the
// end. Nothing outside of them, and for what is no number.
PH_API std::optional<size_t> phPlaceIn(size_t count, const PhVariant &index);
