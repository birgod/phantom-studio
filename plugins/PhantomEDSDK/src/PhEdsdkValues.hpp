#pragma once

#include <cstdint>
#include <string>

// What the SDK's property codes mean, in the words PhStillControl uses: "1/125",
// "5.6", "400", "+1/3", "Daylight". No SDK types, so the tables can be tested
// anywhere.
enum class PhEdsdkValueKind : uint8_t {
  Iso,
  Aperture,
  ShutterSpeed,
  ExposureCompensation,
  WhiteBalance,
  AeMode,
  DriveMode,
  ImageQuality,
  Number,
};

// A code with no name comes out in hex, so it can still be listed and chosen.
std::string phEdsdkValueText(PhEdsdkValueKind kind, uint32_t code);

// How many files one shot gives at this image quality: 2 for RAW + JPEG.
int phEdsdkFilesPerShot(uint32_t imageQuality);

// Why, in words. EdsError is a uint32.
std::string phEdsdkErrorText(uint32_t error);
