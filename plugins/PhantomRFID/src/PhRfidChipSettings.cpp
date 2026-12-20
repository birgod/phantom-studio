#include "PhRfidChipSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhRfidChipSettings>("RfidChipSettings")
      .module("RFID")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Hardware")
      .property("rdm6300Ports", &PhRfidChipSettings::rdm6300Ports)
      .meta(PhMeta::Description,
            "Serial devices with an RDM6300 attached. They cannot be detected "
            "-- the module only speaks when a tag arrives.")
      .property("pn532Ports", &PhRfidChipSettings::pn532Ports)
      .meta(PhMeta::Description,
            "Serial devices with a PN532 attached. Each is checked before it "
            "is offered.")
      .property("wedgeDevices", &PhRfidChipSettings::wedgeDevices)
      .meta(PhMeta::Description,
            "Input devices that are keyboard-emulating card readers. Only "
            "needed when the device name does not identify it -- a real "
            "keyboard named here is taken from the desktop.");
}
