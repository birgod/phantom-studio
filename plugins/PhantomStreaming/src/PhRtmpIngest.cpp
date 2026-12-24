#include "PhRtmpIngest.hpp"

#include <core/PhArrivalClock.hpp>
#include <core/PhHostClock.hpp>
#include <core/PhImage.hpp>
#include <core/PhLog.hpp>
#include <media/PhMediaStreamDecoder.hpp>
#include "PhRtmpServer.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <utility>

namespace {
constexpr int kAudioBacklogSeconds = 1;
} // namespace

struct PhRtmpIngest::Impl {
  std::string name;
  uint16_t port = 0;
  std::shared_ptr<PhRtmpServer> server;

  std::mutex decodeMutex;
  const void *session = nullptr;
  PhMediaStreamDecoder video;
  bool videoOpen = false;
  std::atomic<bool> acceptYuv{false};
  std::vector<uint8_t> avcC;
  // Pictures held back to be shown in presentation order, should the decoder
  // hand B-frame streams out in decode order (low-latency decoding may).
  std::vector<std::pair<double, std::shared_ptr<PhImage>>> reorder;
  bool reordering = false;
  double lastDecodedPts = -1.0;
  double lastPublishedPts = -1.0;
  int64_t lastDtsMs = -1;
  int64_t frameMs = 33;
  int32_t maxCtsMs = 0;
  PhMediaStreamDecoder audio;
  bool audioOpen = false;
  std::vector<uint8_t> asc;
  std::vector<float> pcm;

  mutable std::mutex frameMutex;
  PhVideoFrame latest;
  PhArrivalClock arrivals;
  uint64_t frameCount = 0;

  std::mutex audioMutex;
  std::vector<float> ring;
  int ringChannels = 0;
  int ringRate = 48000;

  void publish(std::shared_ptr<PhImage> image, double pts) {
    PhVideoFrame frame = phVideoFrameFromImage(std::move(image), pts);
    if (!frame.isValid())
      return;
    std::lock_guard lock(frameMutex);
    frame.sequence = frameCount + 1;
    frame.captureTimeNs = arrivals.note(PhHostClock::now());
    latest = std::move(frame);
    ++frameCount;
  }

  void resetVideo() {
    reorder.clear();
    reordering = false;
    lastDecodedPts = lastPublishedPts = -1.0;
    lastDtsMs = -1;
    frameMs = 33;
    maxCtsMs = 0;
  }

  // A decoded picture, on its way to `latest` in presentation order.
  void decoded(std::shared_ptr<PhImage> image, double pts) {
    if (!reordering && lastDecodedPts >= 0.0 && pts < lastDecodedPts) {
      reordering = true;
      PH_LOG_DEBUG("PhantomStreaming: '{}' decodes out of order; reordering",
                   name);
    }
    lastDecodedPts = pts;
    reorder.emplace_back(pts, std::move(image));
    // B-frames are shown at most maxCts after they are decoded.
    const int64_t frame = std::max<int64_t>(1, frameMs);
    const int depth =
        reordering ? std::clamp(int((maxCtsMs + frame - 1) / frame), 1, 4) : 0;
    while (static_cast<int>(reorder.size()) > depth) {
      auto first = std::min_element(
          reorder.begin(), reorder.end(),
          [](const auto &a, const auto &b) { return a.first < b.first; });
      auto [framePts, picture] = std::move(*first);
      reorder.erase(first);
      if (framePts <= lastPublishedPts)
        continue; // never step back in time
      lastPublishedPts = framePts;
      publish(std::move(picture), framePts);
    }
  }
};

PhRtmpIngest::PhRtmpIngest(std::string name, uint16_t port)
    : _impl(std::make_unique<Impl>()) {
  _impl->name = name.empty() ? "phantom" : std::move(name);
  _impl->port = port;
}

PhRtmpIngest::~PhRtmpIngest() { close(); }

const std::string &PhRtmpIngest::name() const { return _impl->name; }
uint16_t PhRtmpIngest::port() const {
  return _impl->server ? _impl->server->port() : _impl->port;
}

bool PhRtmpIngest::open() {
  if (_impl->server)
    return true;
  std::string error;
  _impl->server = PhRtmpServer::acquire(_impl->port, &error);
  if (!_impl->server) {
    PH_LOG_ERROR("PhantomStreaming: cannot receive RTMP '{}': {}", _impl->name,
                 error);
    return false;
  }
  _impl->server->publish(_impl->name, shared_from_this());
  PH_LOG_INFO("PhantomStreaming: publish to rtmp://localhost:{}/live/{}",
              _impl->server->port(), _impl->name);
  return true;
}

void PhRtmpIngest::close() {
  if (!_impl || !_impl->server)
    return;
  _impl->server->unpublish(_impl->name, this);
  _impl->server.reset();
  {
    std::lock_guard lock(_impl->decodeMutex);
    _impl->session = nullptr;
  }
  std::lock_guard lock(_impl->frameMutex);
  _impl->latest = {};
}

bool PhRtmpIngest::isOpen() const { return _impl->server != nullptr; }

bool PhRtmpIngest::isReceiving() const {
  std::lock_guard lock(_impl->decodeMutex);
  return _impl->session != nullptr;
}

uint64_t PhRtmpIngest::frameCount() const {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->frameCount;
}

PhVideoFrame PhRtmpIngest::acquireFrame() {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->latest;
}

void PhRtmpIngest::setAcceptCompressedVideo(bool accept) {
  _impl->acceptYuv = accept;
}

int PhRtmpIngest::audioSampleRate() const { return _impl->ringRate; }

int PhRtmpIngest::readAudio(float *out, int frames, int channels) {
  if (!out || frames <= 0 || channels <= 0)
    return 0;
  std::lock_guard lock(_impl->audioMutex);
  const int have = _impl->ringChannels;
  if (have <= 0)
    return 0;
  const int count =
      std::min(static_cast<int>(_impl->ring.size()) / have, frames);
  for (int f = 0; f < count; ++f)
    for (int c = 0; c < channels; ++c)
      out[static_cast<size_t>(f) * channels + c] =
          _impl->ring[static_cast<size_t>(f) * have + std::min(c, have - 1)];
  _impl->ring.erase(_impl->ring.begin(),
                    _impl->ring.begin() + static_cast<size_t>(count) * have);
  return count;
}

void PhRtmpIngest::begin(const void *session) {
  std::lock_guard lock(_impl->decodeMutex);
  if (_impl->session && _impl->session != session)
    PH_LOG_INFO(
        "PhantomStreaming: a new RTMP publisher replaced the one on '{}'",
        _impl->name);
  _impl->session = session;
  _impl->video.close();
  _impl->audio.close();
  _impl->videoOpen = _impl->audioOpen = false;
  _impl->resetVideo();
  _impl->avcC.clear();
  _impl->asc.clear();
}

void PhRtmpIngest::end(const void *session) {
  std::lock_guard lock(_impl->decodeMutex);
  if (_impl->session != session)
    return;
  _impl->session = nullptr;
  _impl->video.close();
  _impl->audio.close();
  _impl->videoOpen = _impl->audioOpen = false;
}

void PhRtmpIngest::videoConfig(const void *session, const uint8_t *avcC,
                               size_t size) {
  std::lock_guard lock(_impl->decodeMutex);
  if (_impl->session != session || !avcC || size == 0)
    return;
  std::vector<uint8_t> config(avcC, avcC + size);
  if (_impl->videoOpen && config == _impl->avcC)
    return;
  _impl->avcC = std::move(config);
  _impl->resetVideo();
  PhMediaStreamDecoder::VideoConfig v;
  v.extraData = _impl->avcC;
  v.bitstream = PhMediaBitstream::LengthPrefixed;
  // Each picture as soon as it is decoded: Media Foundation's H.264 decoder
  // otherwise holds back about a second of pictures. Should B-frames then
  // come out in decode order, decoded() puts them back in order.
  v.lowLatency = true;
  v.rgba = !_impl->acceptYuv;
  v.hardware = PhMediaHardware::Prefer;
  _impl->videoOpen = _impl->video.openVideo(v);
  if (!_impl->videoOpen)
    PH_LOG_ERROR("PhantomStreaming: no decoder for '{}': {}", _impl->name,
                 _impl->video.lastError());
}

void PhRtmpIngest::video(const void *session, const uint8_t *data, size_t size,
                         int64_t dtsMs, int32_t ctsMs, bool keyframe) {
  std::lock_guard lock(_impl->decodeMutex);
  if (_impl->session != session || !_impl->videoOpen)
    return;
  Impl &m = *_impl;
  if (m.lastDtsMs >= 0 && dtsMs > m.lastDtsMs)
    m.frameMs = dtsMs - m.lastDtsMs;
  m.lastDtsMs = dtsMs;
  m.maxCtsMs = std::max(m.maxCtsMs, ctsMs);
  const double pts = double(dtsMs + ctsMs) / 1000.0;
  if (m.video.send(data, size, pts, keyframe) == PhMediaStreamResult::Error) {
    m.video.reset(); // RTMP is reliable: only a broken encoder gets here
    m.resetVideo();
    return;
  }
  m.video.setRgba(!m.acceptYuv);
  for (;;) {
    std::shared_ptr<PhImage> image;
    double framePts = 0.0;
    if (m.video.receiveVideo(image, &framePts) != PhMediaStreamResult::Ok)
      break;
    m.decoded(std::move(image), framePts);
  }
}

void PhRtmpIngest::audioConfig(const void *session, const uint8_t *asc,
                               size_t size) {
  std::lock_guard lock(_impl->decodeMutex);
  if (_impl->session != session || !asc || size == 0)
    return;
  std::vector<uint8_t> config(asc, asc + size);
  if (_impl->audioOpen && config == _impl->asc)
    return;
  _impl->asc = std::move(config);
  PhMediaStreamDecoder::AudioConfig a;
  a.codec = PhMediaAudioCodec::AAC;
  a.extraData = _impl->asc;
  _impl->audioOpen = _impl->audio.openAudio(a);
  if (!_impl->audioOpen)
    PH_LOG_WARN("PhantomStreaming: no AAC decoder for '{}': {}", _impl->name,
                _impl->audio.lastError());
}

void PhRtmpIngest::audio(const void *session, const uint8_t *data,
                         size_t size) {
  std::lock_guard lock(_impl->decodeMutex);
  if (_impl->session != session || !_impl->audioOpen)
    return;
  if (_impl->audio.send(data, size, -1.0) == PhMediaStreamResult::Error)
    return;
  const PhMediaStreamInfo info = _impl->audio.info();
  _impl->pcm.resize(4096 * 8);
  for (;;) {
    int frames = 0;
    if (_impl->audio.receiveAudio(_impl->pcm.data(), 4096, frames) !=
            PhMediaStreamResult::Ok ||
        frames <= 0)
      break;
    const PhMediaStreamInfo now = _impl->audio.info();
    const int channels = std::max(1, now.channels);
    std::lock_guard ringLock(_impl->audioMutex);
    if (_impl->ringChannels != channels)
      _impl->ring.clear();
    _impl->ringChannels = channels;
    _impl->ringRate = now.sampleRate > 0 ? now.sampleRate : info.sampleRate;
    _impl->ring.insert(_impl->ring.end(), _impl->pcm.begin(),
                       _impl->pcm.begin() +
                           static_cast<size_t>(frames) * channels);
    const size_t limit =
        static_cast<size_t>(kAudioBacklogSeconds) * _impl->ringRate * channels;
    if (_impl->ring.size() > limit)
      _impl->ring.erase(_impl->ring.begin(),
                        _impl->ring.begin() + (_impl->ring.size() - limit));
  }
}
