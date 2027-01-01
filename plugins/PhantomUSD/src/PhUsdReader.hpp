#pragma once

#include "codec/3d/Ph3dCodec.hpp"

#include <map>
#include <memory>
#include <string>

class PhUsdMotion;

// For a stage that does not say these itself.
struct PhUsdReadOptions {
  bool zUp = false;
  double metersPerUnit = 0.01;
  // The variants to take where not the file's own, as phUsdTakeVariants.
  std::map<std::string, std::string> variants;
  bool operator==(const PhUsdReadOptions &) const = default;
};

// Reads the stage a file opens, in the engine's frame and metres. False when it
// cannot be opened; the reason is in the log. `motion` is what the moments of
// what moves by itself are read from, and null when nothing does.
bool phUsdRead(const std::string &filepath, const PhUsdReadOptions &options,
               Ph3dDecodeResult &out,
               std::shared_ptr<const PhUsdMotion> *motion = nullptr);
