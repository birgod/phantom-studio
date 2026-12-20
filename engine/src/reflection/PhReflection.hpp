#pragma once

#include "reflection/PhEnum.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhModule.hpp"
#include "reflection/PhRegistrationBlock.hpp"
#include "reflection/PhType.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

#define PH_CONCAT_IMPL(a, b) a##b
#define PH_CONCAT(a, b) PH_CONCAT_IMPL(a, b)
#define PH_UNIQUE_NAME(base) PH_CONCAT(base, __LINE__)

#define _PH_REGISTRATION_IMPL(counter)                                         \
  static void PH_CONCAT(ph_registration_block_, counter)();                    \
  static const PhRegistrationBlock PH_CONCAT(ph_registration_, counter){       \
      &PH_CONCAT(ph_registration_block_, counter)};                            \
  static void PH_CONCAT(ph_registration_block_, counter)()

#define PH_REGISTRATION _PH_REGISTRATION_IMPL(__COUNTER__)
