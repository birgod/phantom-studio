#pragma once

#include "codec/3d/Ph3dCodec.hpp"

#include <string>

// For a stage that does not say these itself.
struct PhUsdReadOptions {
  bool zUp = false;
  double metersPerUnit = 0.01;
};

// Reads the stage a file opens, in the engine's frame and metres. False when it
// cannot be opened; the reason is in the log.
bool phUsdRead(const std::string &filepath, const PhUsdReadOptions &options,
               Ph3dDecodeResult &out);
