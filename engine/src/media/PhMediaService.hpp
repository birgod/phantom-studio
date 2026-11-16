#pragma once

#include "device/PhDeviceService.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <string>

class PhMediaSource;

// A device's live picture and sound as a media source: a stream, a capture
// card. A Media Player, a Media Texture and a preview take it from here rather
// than from a sensor, so the sound, the frame's timecode and GPU-ready blocks
// (HAP) come with it. The source is the device's own capture, held open while
// the device is enabled; every caller gets the same one.
class PH_API PhMediaService : public PhDeviceService {
public:
  static constexpr const char *kKind = "media";

  explicit PhMediaService(std::function<std::shared_ptr<PhMediaSource>()> open,
                          std::string name = "Media")
      : PhDeviceService(kKind, std::move(name)), _open(std::move(open)) {}

  // What is running now. Asked again every frame: the device swaps it when it
  // is told to read another stream or input.
  std::shared_ptr<PhMediaSource> openSource() const {
    return _open ? _open() : nullptr;
  }

private:
  std::function<std::shared_ptr<PhMediaSource>()> _open;
};
