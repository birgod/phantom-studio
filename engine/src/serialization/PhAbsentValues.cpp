#include "serialization/PhAbsentValues.hpp"

#include "core/PhObject.hpp"

#include <memory>

const PhArchive *PhAbsentValues::find(const PhObject &object,
                                      const std::string &property) {
  const PhAbsentValues *absent = object.absentValues();
  if (!absent)
    return nullptr;
  const auto it = absent->_values.find(property);
  return it != absent->_values.end() ? &it->second : nullptr;
}

void PhAbsentValues::keep(PhObject &object, const std::string &property,
                          const PhArchive &value) {
  if (!object.absentValues())
    object.setAbsentValues(std::make_shared<PhAbsentValues>());
  object.absentValues()->_values[property] = value;
}

void PhAbsentValues::forget(PhObject &object, const std::string &property) {
  if (PhAbsentValues *absent = object.absentValues())
    absent->_values.erase(property);
}
