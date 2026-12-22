#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <map>
#include <string>

class PhObject;

// What the file held that this run cannot make: a property's value that is an
// object of a type nothing loaded makes -- a plugin's, turned off for the
// project or not installed -- as the file had it. It is written back while the
// property is still empty, so opening and saving without the plugin does not
// lose it; opened again with the plugin, the value is built.
//
// The object carries it (PhObject::absentValues) without knowing what it is.
class PH_API PhAbsentValues {
public:
  // Null when `object` has none for `property`.
  static const PhArchive *find(const PhObject &object,
                               const std::string &property);
  static void keep(PhObject &object, const std::string &property,
                   const PhArchive &value);

private:
  std::map<std::string, PhArchive> _values;
};
