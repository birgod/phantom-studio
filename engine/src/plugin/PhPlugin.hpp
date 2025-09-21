#pragma once

#include "PhClass.hpp"

class PH_API PhPlugin : public PhClass {
  PH_CLASS(PhPlugin, PhClass)

public:
  PhPlugin();
  virtual ~PhPlugin() = default; // Virtual destructor for base class

  // Basic plugin lifecycle methods (pure virtual)
  PH_PURE_VIRTUAL_METHOD(bool, initialize);
  PH_PURE_VIRTUAL_METHOD(void, finalize);
};

PH_REGISTER_ABSTRACT_CLASS(PhPlugin)
