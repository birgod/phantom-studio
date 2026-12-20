#include "PhFtdiSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhFtdiSettings>("FtdiSettings")
      .module("FTDI")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "Project")
      .type_meta(PhMeta::SettingsDomain, "Runtime")
      .type_meta(PhMeta::Category, "Hardware")
      .property("extraIds", &PhFtdiSettings::extraIds)
      .meta(PhMeta::Description,
            "Extra USB ids to scan, as \"vid:pid\". Only needed for parts "
            "programmed with a customer id -- no scan of FTDI's own ids finds "
            "them.");
}
