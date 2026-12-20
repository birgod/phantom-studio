#include "device/rfid/PhRfidSettings.hpp"

#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

PH_REGISTRATION {
  PhType<PhRfidSettings>("RfidSettings")
      .module("RFID")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Hardware")
      .property("keys", &PhRfidSettings::keys)
      .meta(PhMeta::Secret)
      .meta(PhMeta::Description,
            "Card keys by name, as hex. A node names one; the bytes never "
            "leave this file.");
}
