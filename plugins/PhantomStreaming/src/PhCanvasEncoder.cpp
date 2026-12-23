#include "PhCanvasEncoder.hpp"

#include <core/PhLog.hpp>
#include <core/PhYuvConversion.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
constexpr int kRate = 48000;
constexpr double kVideoTimescale = 90000.0;
// How far sound may trail the picture before silence makes up the rest.
constexpr double kAudioSlack = 0.2;
// Packets of sound kept for the first picture: ten seconds of them.
constexpr size_t kMaxEarlyAudio = 470;
// How much an encoder may have waiting: enough for it to start up and to ride
// out a slow moment, and more than it holds back on its own account.
constexpr double kMostWaitingSeconds = 0.5;
constexpr size_t kLeastWaiting = 8;
// What looking ahead and reordering hold back on top, without lowLatency.
constexpr size_t kLookahead = 60;
// HDR's YUV: BT.2020's matrix, video range, as players expect it.
constexpr PhYuvEncoding kHdrYuv{PhYuvMatrix::BT2020, false};

// HEVC Main 10 from P010, its colour stated in the VUI.
void makeHdr(PhMediaStreamEncoder::VideoConfig &video,
             const PhColorSpace &color, const PhHdrMetadata &hdr) {
  video.codec = PhMediaVideoCodec::HEVC;
  video.profile = PhMediaVideoProfile::HevcMain10;
  video.inputFormat = PhPixelFormat::P010;
  video.color = color;
  video.yuv = kHdrYuv;
  video.hdr = hdr;
}

int planeStride(int width, int plane) {
  constexpr PhPixelFormat f = PhPixelFormat::P010;
  return static_cast<int>(phImageRowBytes(phImagePlaneWidth(width, f, plane),
                                          phImagePlaneFormat(f, plane)));
}
} // namespace

bool PhCanvasEncoder::canEncodeHdr(int width, int height, std::string *error) {
  PhMediaStreamEncoder::VideoConfig video;
  video.width = std::max(2, width & ~1);
  video.height = std::max(2, height & ~1);
  makeHdr(video, {PhColorPrimaries::BT2020, PhColorTransfer::Pq}, {});
  video.lowLatency = true;
  video.maxBFrames = 0;
  video.hardware = PhMediaHardware::Prefer;
  PhMediaStreamEncoder encoder;
  const bool ok = encoder.openVideo(video);
  if (!ok && error)
    *error = encoder.lastError();
  return ok;
}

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
  video.gopSize =
      std::max(1, static_cast<int>(std::lround(_settings.frameRate *
                                               _settings.keyframeInterval)));
  video.maxBFrames = _settings.lowLatency ? 0 : -1;
  video.lowLatency = _settings.lowLatency;
  video.repeatParameterSets = _settings.repeatParameterSets;
  video.bitstream = _settings.bitstream;
  video.hardware = PhMediaHardware::Prefer;
  if (hdr()) {
    makeHdr(video, _settings.color, _settings.hdr);
    _p010 = PhImage(_settings.width, _settings.height, PhPixelFormat::P010);
  }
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
  _keyframeDue = ptsSec;
  _audioSamples = 0;
  _open = true;
  return true;
}

size_t PhCanvasEncoder::mostWaiting() const {
  const auto frames = static_cast<size_t>(std::max(0.0, _settings.frameRate) *
                                          kMostWaitingSeconds);
  return std::max(frames, kLeastWaiting) +
         (_settings.lowLatency ? 0 : kLookahead);
}

bool PhCanvasEncoder::takesFrame() {
  if (_open && !_finished)
    drain();
  return _waiting.size() < mostWaiting();
}

bool PhCanvasEncoder::sendVideo(const uint8_t *pixels, int stride,
                                double ptsSec) {
  if (_finished || !open(ptsSec))
    return false;
  if (!takesFrame()) {
    ++_leftOut;
    _keyframeLate = true;
    return true;
  }
  if (ptsSec >= _keyframeDue) {
    if (std::exchange(_keyframeLate, false))
      _video.requestKeyframe();
    _keyframeDue = ptsSec + _settings.keyframeInterval;
  }
  PhMediaStreamResult sent;
  if (hdr()) {
    constexpr PhPixelFormat f = PhPixelFormat::P010;
    const int w = _settings.width;
    const int h = _settings.height;
    if (!phConvertRgb10a2ToP010(
            pixels, stride, _p010.data() + phImagePlaneOffset(w, h, f, 0),
            planeStride(w, 0), _p010.data() + phImagePlaneOffset(w, h, f, 1),
            planeStride(w, 1), w, h, kHdrYuv)) {
      _error = "the frame could not be converted to P010";
      return false;
    }
    sent = _video.sendVideo(_p010, ptsSec);
  } else {
    sent = _video.sendVideo(pixels, stride, ptsSec);
  }
  if (sent == PhMediaStreamResult::Error) {
    _error = _video.lastError();
    return false;
  }
  _waiting.push_back(ptsSec);
  const double audioNow = _audioStart + double(_audioSamples) / kRate;
  if (audioNow < ptsSec - kAudioSlack) {
    const int missing = static_cast<int>((ptsSec - audioNow) * kRate);
    std::vector<float> silence(static_cast<size_t>(missing) * 2, 0.0f);
    pushAudio48k(silence.data(), missing);
  }
  drain();
  return true;
}

void PhCanvasEncoder::sendAudio(const float *interleaved, int frames,
                                int channels, int sampleRate) {
  if (!_open || _finished)
    return;
  const size_t out =
      _toStereo.push(interleaved, frames, channels, sampleRate, _stereo);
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
  if (_audio.sendAudio(stereo, frames,
                       _audioSamples == 0 ? _audioStart : -1.0) ==
      PhMediaStreamResult::Ok)
    _audioSamples += frames;
}

void PhCanvasEncoder::deliverVideo(const PhMediaPacket &packet) {
  // Half a millisecond: ticks do not hold a time exactly.
  const double shown = double(packet.pts) / kVideoTimescale + 0.0005;
  while (!_waiting.empty() && _waiting.front() <= shown)
    _waiting.pop_front();
  if (!_configured) {
    const PhMediaStreamInfo video = _video.info();
    const PhMediaStreamInfo audio = _audio.info();
    if (video.extraData.empty() || audio.extraData.empty())
      return;
    Config config;
    config.width = _settings.width;
    config.height = _settings.height;
    config.frameRate = _settings.frameRate;
    config.codec = hdr() ? PhMediaVideoCodec::HEVC : PhMediaVideoCodec::H264;
    config.videoConfig = video.extraData;
    if (hdr()) {
      config.color = _settings.color;
      config.hdr = _settings.hdr;
    }
    config.sampleRate = kRate;
    config.channels = 2;
    config.audioSpecificConfig = audio.extraData;
    config.audioDelay = audio.encoderDelay;
    _sink.configure(config);
    _configured = true;
  }
  _sink.video(packet);
  for (const PhMediaPacket &early : _earlyAudio)
    _sink.audio(early);
  _earlyAudio.clear();
}

void PhCanvasEncoder::deliverAudio(PhMediaPacket &packet) {
  if (_configured) {
    _sink.audio(packet);
    return;
  }
  if (_earlyAudio.size() >= kMaxEarlyAudio)
    _earlyAudio.pop_front();
  _earlyAudio.push_back(std::move(packet));
  packet = {};
}

void PhCanvasEncoder::drain() {
  PhMediaPacket packet;
  while (_video.receive(packet) == PhMediaStreamResult::Ok)
    deliverVideo(packet);
  while (_audio.receive(packet) == PhMediaStreamResult::Ok)
    deliverAudio(packet);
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
    if (r == PhMediaStreamResult::Ok)
      deliverVideo(packet);
  }
  for (int guard = 0; guard < 100000; ++guard) {
    const PhMediaStreamResult r = _audio.receive(packet);
    if (r == PhMediaStreamResult::End || r == PhMediaStreamResult::Error)
      break;
    if (r == PhMediaStreamResult::Ok)
      deliverAudio(packet);
  }
  _sink.finish();
}
