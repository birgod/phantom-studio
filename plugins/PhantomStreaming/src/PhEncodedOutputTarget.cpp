#include "PhEncodedOutputTarget.hpp"

#include <core/PhLog.hpp>

#include <algorithm>

namespace {
PhCanvasEncoder::Settings even(PhCanvasEncoder::Settings s) {
  // H.264 takes even sizes only.
  s.width = std::max(2, s.width & ~1);
  s.height = std::max(2, s.height & ~1);
  return s;
}
} // namespace

PhEncodedOutputTarget::PhEncodedOutputTarget(PhCanvasEncoder::Settings settings)
    : PhReadbackOutputTarget("PhStreamingSend", even(settings).width,
                             even(settings).height),
      _settings(even(settings)) {}

PhEncodedOutputTarget::~PhEncodedOutputTarget() = default;

bool PhEncodedOutputTarget::openOutput() {
  std::string error;
  if (!openSink(error)) {
    PH_LOG_ERROR("PhantomStreaming: {}", error);
    return false;
  }
  return true;
}

void PhEncodedOutputTarget::closeOutput() {
  if (_encoder)
    _encoder->finish();
  _encoder.reset();
  closeSink();
}

void PhEncodedOutputTarget::sendVideo(const uint8_t *rgba, int width, int) {
  if (!_encoder) {
    // The scene's rate is known by the first frame.
    PhCanvasEncoder::Settings s = _settings;
    s.frameRate = frameRate().toFps();
    _encoder = std::make_unique<PhCanvasEncoder>(s, sink());
  }
  if (_keyframe.exchange(false))
    _encoder->requestKeyframe();
  _encoder->sendVideo(rgba, width * 4, secondsSinceOpen());
}

void PhEncodedOutputTarget::sendAudio(const float *interleaved, int frames,
                                      int channels, int sampleRate) {
  // Sound before the first picture has no timeline to go on yet.
  if (_encoder)
    _encoder->sendAudio(interleaved, frames, channels, sampleRate);
}
