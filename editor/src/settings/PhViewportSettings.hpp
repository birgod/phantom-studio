#pragma once

#include <settings/PhSettings.hpp>

// How the 3D viewport responds to a mouse and a touchpad.
//
// User scope: how fast an orbit should feel, and which way a scroll should go,
// is a matter of the hand and the hardware -- not something a project decides
// for everyone. Editor domain: a build never navigates a viewport.
class PhViewportSettings : public PhSettings {
public:
  float orbitSensitivity = 0.005f;
  float zoomSensitivity = 0.001f;
  bool invertZoom = false;
};
