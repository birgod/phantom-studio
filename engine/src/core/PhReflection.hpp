#pragma once

#include "PhEnum.hpp"
#include "PhType.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"

// Helper macro for concatenation
#define PH_CONCAT_IMPL(a, b) a##b
#define PH_CONCAT(a, b) PH_CONCAT_IMPL(a, b)

// Unique variable name generator
#define PH_UNIQUE_NAME(base) PH_CONCAT(base, __LINE__)

// Quick registration helper
#define PH_REGISTER_TYPE(Type)                                                 \
  static auto PH_UNIQUE_NAME(ph_type_) = PhType<Type>(#Type)

// Usage example macro
#define PH_BEGIN_TYPE(Type)                                                    \
  {                                                                            \
    auto &type = PhType<Type>(#Type)

#define PH_END_TYPE()                                                          \
  ;                                                                            \
  }

// Registration macro
#define _PH_REGISTRATION_IMPL(counter)                                         \
  static void PH_CONCAT(ph_auto_register_function_, counter)();                \
  static const int PH_CONCAT(ph_auto_register_dummy_, counter) = []() {        \
    PH_CONCAT(ph_auto_register_function_, counter)();                          \
    return 0;                                                                  \
  }();                                                                         \
  static void PH_CONCAT(ph_auto_register_function_, counter)()

#define PH_REGISTRATION _PH_REGISTRATION_IMPL(__COUNTER__)
