#pragma once

#include "audio/dsp/PhAudioSampler.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// An instrument as an .sfz file has it: text that says which recording is for
// which keys. What it says is read here; the recordings are read by whoever has
// their files.
struct PhSfzRegion {
  PhSampleZone zone;  // with no clip yet
  std::string sample; // its file, beside the .sfz; "" for silence
  // Not said, so as the recording itself has it.
  bool isRootSaid = false;
  bool isPlaySaid = false;
  bool isLoopSaid = false;
};

struct PH_API PhSfz {
  std::vector<PhSfzRegion> regions;
  int switchKey = -1;
  std::array<uint8_t, 128> controls{};
  // Regions for what is not played: a sound of the key coming up, a generator.
  int leftOut = 0;
  std::string why; // what is wrong with it, or ""

  // `include` has the text of a file it names, or nothing.
  using Include =
      std::function<std::optional<std::string>(const std::string &path)>;
  static PhSfz read(std::string_view text, const Include &include = {});
};
