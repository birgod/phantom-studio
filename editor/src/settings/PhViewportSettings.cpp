#include "settings/PhViewportSettings.hpp"

#include <reflection/PhReflection.hpp>
#include <settings/PhSettingsMeta.hpp>

PH_REGISTRATION {
  PhType<PhViewportSettings>("ViewportSettings")
      .module("Editor")
      .base_class<PhSettings>()
      .constructor<>()
      .type_meta(PhMeta::SettingsScope, "User")
      .type_meta(PhMeta::SettingsDomain, "Editor")
      .type_meta(PhMeta::Category, "Viewport")
      .property("orbitSensitivity", &PhViewportSettings::orbitSensitivity)
      .meta(PhMeta::Min, 0.0005)
      .meta(PhMeta::Max, 0.05)
      .meta(PhMeta::Decimals, 4)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How far an orbit drag turns the view.")
      .property("zoomSensitivity", &PhViewportSettings::zoomSensitivity)
      .meta(PhMeta::Min, 0.0001)
      .meta(PhMeta::Max, 0.01)
      .meta(PhMeta::Decimals, 4)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How far one scroll notch zooms.")
      .property("invertZoom", &PhViewportSettings::invertZoom)
      .meta(PhMeta::Description, "Natural scrolling: scroll down to zoom in.");
}
