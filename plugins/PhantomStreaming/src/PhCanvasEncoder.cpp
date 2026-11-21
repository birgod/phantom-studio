#include "PhCanvasEncoder.hpp"

#include <core/PhLog.hpp>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kRate = 48000;
// How far sound may trail the picture before silence makes up the rest.
constexpr double kAudioSlack = 0.2;
} // namespace

PhCanvasEncoder::PhCanvasEncoder(Settings settings, Sink &sink)
    : _settings(settings), _sink(sink) {
  _settings.width = std::max(2, _settings.width & ~1);
  _settings.height = std::max(2, _settings.height & ~1);
}

bool PhCanvasEncoder::open(double ptsSec) {
  if (_open)
    return true;
  if (_failed)
    return false;
  PhMediaStreamEncoder::VideoConfig video;
  video.width = _settings.width;
  video.height = _settings.height;
  video.frameRate = _settings.frameRate;
  video.inputFormat = PhPixelFormat::RGBA8;
  video.bitrate = _settings.bitrate;
  video.profile = _settings.profile;
  video.gopSize = std::max(1, static_cast<int>(std::lround(_settings.frameRate *
                                                           _settings.keyframeInterval)));
  video.maxBFrames = _settings.lowLatency ? 0 : -1;
  video.lowLatency = _settings.lowLatency;
  video.repeatParameterSets = _settings.repeatParameterSets;
  video.bitstream = _settings.bitstream;
  video.hardware = PhMediaHardware::Prefer;
  PhMediaStreamEncoder::AudioConfig audio;
  audio.codec = PhMediaAudioCodec::AAC;
  audio.sampleRate = kRate;
  audio.channels = 2;
  audio.bitrate = _settings.audioBitrate;
  if (!_video.openVideo(video) || !_audio.openAudio(audio)) {
    _failed = true;
    _error = !_video.isOpen() ? _video.lastError() : _audio.lastError();
    PH_LOG_ERROR("PhantomStreaming: encoders did not open: {}", _error);
    return false;
  }
  _hardware = _video.info().hardware;
  _audioStart = ptsSec;
  _audioSamples = 0;
  _open = true;
  return true;
}

bool PhCanvasEncoder::sendVideo(const uint8_t *rgba, int stride, double ptsSec) {
  if (_finished || !open(ptsSec))
    return false;
  if (_video.sendVideo(rgba, stride, ptsSec) == PhMediaStreamResult::Error) {
    _error = _video.lastError();
    return false;
  }
  const double audioNow = _audioStart + double(_audioSamples) / kRate;
  if (audioNow < ptsSec - kAudioSlack) {
    const int missing = static_cast<int>((ptsSec - audioNow) * kRate);
    std::vector<float> silence(static_cast<size_t>(missing) * 2, 0.0f);
    pushAudio48k(silence.data(), missing);
  }
  drain();
  return true;
}

void PhCanvasEncoder::sendAudio(const float *interleaved, int frames, int channels,
                                int sampleRate) {
  if (!_open || _finished || !interleaved || frames <= 0 || channels <= 0 ||
      sampleRate <= 0)
    return;
  if (_inputRate != sampleRate) {
    _inputRate = sampleRate;
    _resamplers.clear();
    if (sampleRate != kRate)
      for (int c = 0; c < 2; ++c)
        _resamplers.emplace_back(sampleRate, kRate);
  }
  for (int c = 0; c < 2; ++c) {
    const int source = std::min(c, channels - 1);
    _planar[c].resize(static_cast<size_t>(frames));
    for (int f = 0; f < frames; ++f)
      _planar[c][f] = interleaved[static_cast<size_t>(f) * channels + source];
    _resampled[c].clear();
    if (_resamplers.empty())
      _resampled[c] = _planar[c];
    else
      _resamplers[c].push(_planar[c].data(), _planar[c].size(), _resampled[c]);
  }
  const size_t out = std::min(_resampled[0].size(), _resampled[1].size());
  _stereo.resize(out * 2);
  for (size_t f = 0; f < out; ++f) {
    _stereo[f * 2] = _resampled[0][f];
    _stereo[f * 2 + 1] = _resampled[1][f];
  }
  pushAudio48k(_stereo.data(), static_cast<int>(out));
  drain();
}

void PhCanvasEncoder::requestKeyframe() {
  if (_open)
    _video.requestKeyframe();
}

void PhCanvasEncoder::pushAudio48k(const float *stereo, int frames) {
  if (frames <= 0)
    return;
  // The first call starts the audio timeline at the first picture's time.
  if (_audio.sendAudio(stereo, frames, _audioSamples == 0 ? _audioStart : -1.0) ==
      PhMediaStreamResult::Ok)
    _audioSamples += frames;
}

void PhCanvasEncoder::drain() {
  PhMediaPacket packet;
  while (_video.receive(packet) == PhMediaStreamResult::Ok) {
    if (!_configured) {
      const PhMediaStreamInfo video = _video.info();
      const PhMediaStreamInfo audio = _audio.info();
      if (video.extraData.empty() || audio.extraData.empty())
        continue;
      Config config;
      config.width = _settings.width;
      config.height = _settings.height;
      config.frameRate = _settings.frameRate;
      config.avcC = video.extraData;
      config.sampleRate = kRate;
      config.channels = 2;
      config.audioSpecificConfig = audio.extraData;
      _sink.configure(config);
      _configured = true;
    }
    _sink.video(packet);
  }
  while (_audio.receive(packet) == PhMediaStreamResult::Ok)
    if (_configured)
      _sink.audio(packet);
}

void PhCanvasEncoder::finish() {
  if (!_open || _finished)
    return;
  _finished = true;
  _video.flush();
  _audio.flush();
  PhMediaPacket packet;
  for (int guard = 0; guard < 100000; ++guard) {
    const PhMediaStreamResult r = _video.receive(packet);
    if (r == PhMediaStreamResult::End || r == PhMediaStreamResult::Error)
      break;
    if (r == PhMediaStreamResult::Ok && _configured)
      _sink.video(packet);
  }
  for (int guard = 0; guard < 100000; ++guard) {
    const PhMediaStreamResult r = _audio.receive(packet);
    if (r == PhMediaStreamResult::End || r == PhMediaStreamResult::Error)
      break;
    if (r == PhMediaStreamResult::Ok && _configured)
      _sink.audio(packet);
  }
  _sink.finish();
}
