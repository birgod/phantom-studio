#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <map>
#include <string>

class PhObject;

// What the file held that this run cannot make: a property's value that is an
// object of a type nothing loaded makes -- a plugin's, turned off for the
// project or not installed -- as the file had it, or the id of an asset nothing
// opens. It is written back while the property is still empty, so opening and
// saving without the plugin does not lose it; once the plugin is on, the value
// is made (PhReflectionArchive::reviveAbsentValues).
//
// The object carries it (PhObject::absentValues) without knowing what it is.
class PH_API PhAbsentValues {
public:
  // Null when `object` has none for `property`.
  static const PhArchive *find(const PhObject &object,
                               const std::string &property);
  static void keep(PhObject &object, const std::string &property,
                   const PhArchive &value);
  // Once the property has its value.
  static void forget(PhObject &object, const std::string &property);

private:
  std::map<std::string, PhArchive> _values;
};
