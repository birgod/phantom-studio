#include "PhAxisSettings.hpp"

#include <reflection/PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhAxisSettings>("AxisSettings")
      .module("AXIS")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Hardware")
      .property("passwords", &PhAxisSettings::passwords)
      .meta(PhMeta::Secret, true)
      .meta(PhMeta::Description,
            "AXIS cameras' passwords, under \"user@host\" (or \"host\" for any "
            "user). A camera asset names the host and user; the password "
            "never leaves this file.");
}
