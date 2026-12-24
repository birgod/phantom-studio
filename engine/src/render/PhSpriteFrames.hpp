#pragma once

#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <optional>
#include <string>
#include <vector>

// Where each picture of a sheet lies in it, when they are not all of one size
// in rows: what the program that packed them wrote in a file beside it. In
// pixels of the sheet, y down from its top left.
struct PH_API PhSpriteFrames {
  struct Frame {
    std::string name;
    // What the sheet has of it.
    PhRectf part;
    // All of it, with the empty edges the packer trimmed off: `part` where
    // there were none. Can reach over others, or out of the sheet.
    PhRectf whole;
    // For how long it is shown; 0 where the file does not say.
    double seconds = 0.0;
  };
  struct Animation {
    std::string name;
    std::vector<int> frames; // of `frames`, as they follow one another
  };

  PhVector2f size{0.0f, 0.0f}; // of the sheet; 0 where the file does not say
  std::vector<Frame> frames;
  // Those the file names. Of one that names none, the pictures whose names
  // differ in the number at their end ("run_01.png", "run_02.png").
  std::vector<Animation> animations;

  // Null for one there is not.
  const Animation *findAnimation(const std::string &name) const;

  // The JSON of Aseprite and of TexturePacker ("Hash", "Array" and PixiJS).
  // Otherwise nothing, and `error` says why, for a person to read.
  static std::optional<PhSpriteFrames> read(const std::string &json,
                                            std::string &error);
  // Whether it is such a file, however well it can be read.
  static bool isOne(const std::string &json);
};
