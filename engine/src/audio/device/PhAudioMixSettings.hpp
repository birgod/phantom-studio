#pragma once

#include "audio/device/PhAudioBus.hpp"
#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <string>
#include <vector>

// The project's mixes: which buses exist besides the master mix, how wide each
// is, and whether it is heard at the desk.
//
// Committed with the project, unlike PhAudioSettings. What goes on which mix
// is part of the show -- the scene's sources and the output devices name these
// buses -- so it has to arrive with the project on whatever machine opens it.
// Which sound card the master mix comes out of is the other section's
// business, and stays with the machine.
//
// A bus is named, and the name is what everything else holds. Renaming one
// here leaves whatever named it on the master mix until it is pointed at the
// new name.
class PH_API PhAudioMixSettings : public PhSettings {
public:
  float masterGain = 1.0f;

  std::vector<PhAudioBusConfig> buses;

  // The outputs besides the main one, by name: "Monitors", "Foyer". A show
  // has them or it does not; which sound card each is belongs to the machine
  // (PhAudioSettings::outputs), and one a machine has no device for is simply
  // not heard there.
  std::vector<std::string> outputs;

  // Which bus goes to which channels of which output. The patch is the show's,
  // like the buses; which device it lands on is the machine's.
  std::vector<PhAudioRoute> routes;

  void applied() override;
};
