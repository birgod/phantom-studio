#include "core/PhSharedObject.hpp"

// Out of line, so every module names the one type: phIsShared casts to it.
PhSharedObject::~PhSharedObject() = default;

bool phIsShared(const PhObject &object) {
  return dynamic_cast<const PhSharedObject *>(&object) != nullptr;
}
