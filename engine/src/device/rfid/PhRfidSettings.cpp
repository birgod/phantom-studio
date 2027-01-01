#include "device/rfid/PhRfidSettings.hpp"

#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsMeta.hpp"

PH_REGISTRATION {
  PhType<PhRfidSettings>("RfidSettings")
      .module("RFID")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Devices")
      .typeMeta(PhMeta::SettingsTitle, "RFID Keys")
      .property("keys", &PhRfidSettings::keys)
      .meta(PhMeta::Secret)
      .meta(PhMeta::Description,
            "Card keys by name, as hex. A node names one; the bytes never "
            "leave this file.");
}
