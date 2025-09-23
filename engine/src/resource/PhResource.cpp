#include "PhResource.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhResource>("PhResource").constructor<>().base_class<PhObject>();
}

PhResource::PhResource() : PhObject() {}

PhResource::~PhResource() {}
