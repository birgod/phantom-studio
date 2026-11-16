#include "device/rfid/PhRfidAccess.hpp"

#include "core/PhLog.hpp"
#include "device/rfid/PhRfidSettings.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhSettingsServer.hpp"

PhRfidKeyBytes phRfidResolveKey(const PhRfidKey &key) {
  PhRfidKeyBytes resolved;
  resolved.kind = key.kind;
  if (key.name.empty())
    return resolved; // the factory default

  const PhRfidSettings *settings = PhSettingsServer::section<PhRfidSettings>();
  const auto entry = settings
                         ? settings->keys.find(key.name)
                         : std::map<std::string, std::string>::const_iterator();
  if (!settings || entry == settings->keys.end()) {
    PH_LOG_WARN("rfid key '{}' is not set on this machine -- falling back to "
                "the factory default",
                key.name);
    return resolved;
  }
  if (!phRfidFromHex(entry->second, resolved.bytes)) {
    PH_LOG_WARN("rfid key '{}' is not hex", key.name);
    resolved.bytes.clear();
  }
  return resolved;
}

// Shared RFID enums, reflected once for every RFID node's editor.
PH_REGISTRATION {
  PhEnum<PhRfidTechnology>("RfidTechnology")
      .module("RFID")
      .value("Unknown", PhRfidTechnology::Unknown)
      .value("Iso14443A", PhRfidTechnology::Iso14443A)
      .value("Iso14443B", PhRfidTechnology::Iso14443B)
      .value("Iso15693", PhRfidTechnology::Iso15693)
      .value("Felica", PhRfidTechnology::Felica)
      .value("LowFrequency", PhRfidTechnology::LowFrequency);
  PhEnum<PhRfidKeyKind>("RfidKeyKind")
      .module("RFID")
      .value("None", PhRfidKeyKind::None)
      .value("MifareA", PhRfidKeyKind::MifareA)
      .value("MifareB", PhRfidKeyKind::MifareB)
      .value("NtagPassword", PhRfidKeyKind::NtagPassword)
      .value("DesFireAes", PhRfidKeyKind::DesFireAes);
}
