#include "settings/PhGraphSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhEnum<PhGraphWires>("GraphWires")
      .module("Editor")
      .value("Straight", PhGraphWires::Straight)
      .value("Curved", PhGraphWires::Curved);

  PhType<PhGraphSettings>("GraphSettings")
      .module("Editor")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Editor")
      .typeMeta(PhMeta::Category, "Editing")
      .property("wires", &PhGraphSettings::wires)
      .meta(PhMeta::Description,
            "How the wires between nodes are drawn: straight from pin to pin, "
            "or curved.");
}
