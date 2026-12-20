#include "PhFtdiSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhFtdiSettings>("FtdiSettings")
      .module("FTDI")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "Project")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Hardware")
      .property("extraIds", &PhFtdiSettings::extraIds)
      .meta(PhMeta::Description,
            "Extra USB ids to scan, as \"vid:pid\". Only needed for parts "
            "programmed with a customer id -- no scan of FTDI's own ids finds "
            "them.");
}
