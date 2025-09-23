#include "PhObject.hpp"
#include <PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhObject>("PhObject")
      .constructor<int64_t>()
      .defaults({-1})
      .readOnlyProperty("id", &PhObject::getId)
      .property("name", &PhObject::getName, &PhObject::setName);
}

PhObject::PhObject(int64_t id) : _id(id) {}

int64_t PhObject::getId() const { return _id; }

const std::string &PhObject::getName() const { return _name; }

void PhObject::setName(const std::string &name) { _name = name; }
