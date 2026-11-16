#include "scene/PhTimecodeChase.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhFrameStamp.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

std::optional<PhTimelinePlayer::Chase>
phTimecodeChase(PhSensorSourceResource *device, const std::string &offset) {
  auto sensor = device ? device->find<PhTimecodeSensor>() : nullptr;
  if (!sensor)
    return std::nullopt;
  // The same instant on both clocks: the code's is the host's, the
  // timeline's the mix's.
  auto *audio = PhEngine::getInstance().findSubsystem<PhAudioServer>();
  const double clock = audio ? audio->mixTime() : 0.0;
  const auto at = phTimecodeAt(*sensor, PhFrameStamp::now());
  if (!at)
    return std::nullopt;
  const PhTimecode &rate = at->frame.timecode;
  const PhFrameRatio r = rate.ratio();
  if (r.numerator <= 0)
    return std::nullopt;
  const PhTimecode start =
      PhTimecode::fromString(offset, rate.rate(), rate.dropFrame());
  const double startFrames =
      start.isValid() ? static_cast<double>(start.toFrameNumber()) : 0.0;
  PhTimelinePlayer::Chase chase;
  chase.time = (at->frames - startFrames) * r.denominator / r.numerator;
  chase.clock = clock;
  chase.speed = at->frame.speed;
  chase.running = at->frame.running;
  return chase;
}
