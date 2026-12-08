#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhFrameRate.hpp"
#include "scene/PhSceneColorMode.hpp"
#include "settings/PhSettings.hpp"

// Committed with the project: a scene's rate is part of what the project is,
// and a team producing 25fps content should not each set it per scene.
//
// Only newly created scenes read this. A scene that already exists carries its
// own rate and colour mode in its serialized data, and that always wins.
class PH_API PhSceneSettings : public PhSettings {
public:
  PhFrameRate defaultFrameRate = PhFrameRate::Fps_60;
  // SDR: a project that never chose keeps drawing what it always drew.
  PhSceneColorMode defaultColorMode = PhSceneColorMode::Sdr;
};
