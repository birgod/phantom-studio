#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <string>
#include <vector>

// What is wrong with `value` as the JSON Schema `schema` says: one line for
// each, its path first ("items[2].urgent: should be a boolean"); empty when it
// fits. Checks the keywords structured output and tool schemas use -- type,
// enum, const, properties, required, additionalProperties, items, the sizes
// and bounds, pattern, anyOf / oneOf / allOf / not, and $ref into the same
// schema. Others (format, ...) are not checked, so a value is never refused
// for a keyword this does not know.
PH_API std::vector<std::string> phJsonSchemaIssues(const PhArchive &value,
                                                   const PhArchive &schema);

// Why `text` is not a schema to hold a value to: not JSON, or not an object.
// Empty when it is one.
PH_API std::string phJsonSchemaError(const std::string &text);
