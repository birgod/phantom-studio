#include "PhEnumInfo.hpp"
#include "PhTypeInfo.hpp"

std::string PhEnumInfo::getFullName() const {
  if (_parentType) {
    // Forward declaration issue resolved
    return std::string(_parentType->getName()) + "::" + _name;
  }
  return _name;
}
