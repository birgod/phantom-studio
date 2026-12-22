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
  // Decided before the sink opens, which may describe the stream by it.
  _hdr = false;
  if (outputColor() != PhOutputColor::Sdr && protocolCarriesHdr()) {
    std::string why;
    _hdr =
        PhCanvasEncoder::canEncodeHdr(_settings.width, _settings.height, &why);
    if (!_hdr)
      PH_LOG_WARN("PhantomStreaming: no HEVC Main 10 encoder for {} ({}); "
                  "it sends SDR",
                  describe(), why);
  }
  _settings.color = _hdr ? phOutputColorSpace(outputColor()) : PhColorSpace{};
  _settings.hdr = hdrMetadata();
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

void PhEncodedOutputTarget::sendVideo(const uint8_t *pixels, int width, int) {
  if (!_encoder) {
    // The scene's rate is known by the first frame.
    PhCanvasEncoder::Settings s = _settings;
    s.frameRate = frameRate().toFps();
    _encoder = std::make_unique<PhCanvasEncoder>(s, sink());
  }
  const std::optional<double> time =
      frameTime(secondsSinceOpen(), _encoder->settings().frameRate);
  if (!time)
    return;
  if (_keyframe.exchange(false))
    _encoder->requestKeyframe();
  // RGBA8 or, for HDR, RGB10A2: four bytes a pixel either way.
  if (!_encoder->sendVideo(pixels, width * 4, *time))
    encodingFailed(_encoder->lastError());
}

void PhEncodedOutputTarget::sendAudio(const float *interleaved, int frames,
                                      int channels, int sampleRate) {
  // Sound before the first picture has no timeline to go on yet.
  if (_encoder)
    _encoder->sendAudio(interleaved, frames, channels, sampleRate);
}
