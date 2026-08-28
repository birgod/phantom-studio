#include "PhFtdiSettings.hpp"
#include <PhReflection.hpp>

PH_REGISTRATION {
  PhType<PhFtdiSettings>("FtdiSettings")
      .module("Ftdi")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Hardware")
      .property("device", &PhFtdiSettings::device)
      .meta(PhMeta::Description,
            "Which FTDI device to drive: its serial number, its product "
            "string, or \"0403:6014\". Empty takes the first one found.")
      .property("extraIds", &PhFtdiSettings::extraIds)
      .meta(PhMeta::Description,
            "Extra USB ids to scan, as \"vid:pid\". Only needed for parts "
            "programmed with a customer id -- no scan of FTDI's own ids finds "
            "them.");
}
