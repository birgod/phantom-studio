#include "PhObject.hpp"

PhObject::PhObject(int64_t id) : PhClass(), _Id(id) {}

double PhObject::add(double x, double y) { return x + y; }

double PhObject::multiply(double x, double y) { return x * y; }

void PhObject::reset() {
  setId(-1);
  setName("");
}

PH_REGISTER_CLASS(PhObject, int64_t)
