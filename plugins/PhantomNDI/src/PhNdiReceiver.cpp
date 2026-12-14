#include "PhNdiReceiver.hpp"

#include <core/PhArrivalClock.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhImage.hpp>
#include <core/PhLog.hpp>
#include <os/PhThread.hpp>
#include <video/PhVideoFramePool.hpp>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>

namespace {
// How much audio to hold when nobody is draining it. The sender's clock is not
// ours, so without a ceiling a paused consumer would grow this forever.
constexpr int kAudioBacklogSeconds = 1;
} // namespace

// The frame's timecode (100 ns units) as a label at the frame's rate: the
// nearest frame, since a sender stamps where a frame begins. A rate with a
// drop-frame form is read as drop-frame -- NDI does not say, and it is the
// form that keeps to the clock. None when the sender left NDI to make it up.
static std::optional<PhTimecode>
phNdiTimecode(const NDIlib_video_frame_v2_t &frame) {
  if (frame.timecode == NDIlib_send_timecode_synthesize ||
      frame.frame_rate_N <= 0 || frame.frame_rate_D <= 0)
    return std::nullopt;
  float custom = 0.0f;
  const PhFrameRate rate =
      phFrameRateFromRatio(frame.frame_rate_N, frame.frame_rate_D, &custom);
  const bool drop =
      rate == PhFrameRate::Fps_2997 || rate == PhFrameRate::Fps_5994;
  const long double frames = static_cast<long double>(frame.timecode) *
                             frame.frame_rate_N /
                             (10000000.0L * frame.frame_rate_D);
  return PhTimecode::fromFrameNumber(std::llround(frames), rate, drop, custom);
}

struct PhNdiReceiver::Impl {
  std::string sourceName;
  std::string sourceUrl; // empty: the SDK looks the name up itself
  NDIlib_recv_instance_t receiver = nullptr;
  std::jthread thread;

  mutable std::mutex frameMutex;
  PhVideoFrame latest;
  PhArrivalClock arrivals;
  uint64_t frameCount = 0;
  // Buffers are recycled: a 1080p frame is 8MB, and a receiver produces one
  // every 16ms for as long as it runs.
  PhVideoFramePool pool;

  std::mutex audioMutex;
  std::vector<float> audio; // interleaved, at `audioChannels`
  int audioChannels = 0;
  int audioRate = 48000;

  void captureLoop(std::stop_token stop) {
    PhThread::setCurrentThreadName("PhNdiReceiver");
    while (!stop.stop_requested()) {
      NDIlib_video_frame_v2_t video;
      NDIlib_audio_frame_v3_t audioFrame;
      // Blocks briefly, so a stopped receiver is torn down promptly rather
      // than after a whole frame interval.
      const auto type =
          NDIlib_recv_capture_v3(receiver, &video, &audioFrame, nullptr, 100);
      if (type == NDIlib_frame_type_video) {
        takeVideo(video);
        NDIlib_recv_free_video_v2(receiver, &video);
      } else if (type == NDIlib_frame_type_audio) {
        takeAudio(audioFrame);
        NDIlib_recv_free_audio_v3(receiver, &audioFrame);
      }
    }
  }

  void takeVideo(const NDIlib_video_frame_v2_t &frame) {
    if (!frame.p_data || frame.xres <= 0 || frame.yres <= 0)
      return;
    PhVideoFrame published =
        pool.acquire(frame.xres, frame.yres, PhPixelFormat::RGBA8);
    if (!published.isValid())
      return;

    // The pool hands back a const view; filling it before publishing is the
    // one moment this frame is not shared with anyone.
    auto *pixels = const_cast<uint8_t *>(published.planeData[0]);
    const int rowBytes = frame.xres * 4;
    for (int y = 0; y < frame.yres; ++y)
      std::copy_n(frame.p_data +
                      static_cast<size_t>(y) * frame.line_stride_in_bytes,
                  rowBytes, pixels + static_cast<size_t>(y) * rowBytes);
    published.ptsSec = static_cast<double>(frame.timestamp) / 10000000.0;
    published.timecode = phNdiTimecode(frame);

    std::lock_guard lock(frameMutex);
    published.sequence = frameCount + 1;
    published.captureTimeNs = arrivals.note(PhFrameStamp::now());
    latest = std::move(published);
    ++frameCount;
  }

  void takeAudio(const NDIlib_audio_frame_v3_t &frame) {
    if (!frame.p_data || frame.no_channels <= 0 || frame.no_samples <= 0)
      return;
    // NDI sends planar float; everything downstream here is interleaved.
    const auto *planes = reinterpret_cast<const float *>(frame.p_data);
    const int stride = frame.channel_stride_in_bytes / sizeof(float);

    std::lock_guard lock(audioMutex);
    audioChannels = frame.no_channels;
    audioRate = frame.sample_rate;
    const size_t limit = static_cast<size_t>(kAudioBacklogSeconds) *
                         frame.sample_rate * frame.no_channels;
    for (int s = 0; s < frame.no_samples; ++s)
      for (int c = 0; c < frame.no_channels; ++c)
        audio.push_back(planes[static_cast<size_t>(c) * stride + s]);
    if (audio.size() > limit)
      audio.erase(audio.begin(), audio.begin() + (audio.size() - limit));
  }
};

PhNdiReceiver::PhNdiReceiver() : _impl(std::make_unique<Impl>()) {}

PhNdiReceiver::~PhNdiReceiver() { close(); }

const std::string &PhNdiReceiver::sourceName() const {
  return _impl->sourceName;
}

void PhNdiReceiver::setResolvedName(const std::string &name,
                                    const std::string &url) {
  _impl->sourceName = name;
  _impl->sourceUrl = url;
}

bool PhNdiReceiver::open() {
  if (_impl->receiver)
    return true;
  const std::string resolvedName = _impl->sourceName;
  if (resolvedName.empty())
    return false;

  NDIlib_source_t source;
  source.p_ndi_name = resolvedName.c_str();
  source.p_url_address =
      _impl->sourceUrl.empty() ? nullptr : _impl->sourceUrl.c_str();

  NDIlib_recv_create_v3_t desc;
  desc.source_to_connect_to = source;
  // RGBA out of the receiver, so the texture path uploads what it is given.
  // The alternative is fastest-format plus a conversion here, which is the
  // conversion this whole path exists to avoid.
  desc.color_format = NDIlib_recv_color_format_RGBX_RGBA;
  desc.bandwidth = NDIlib_recv_bandwidth_highest;
  desc.allow_video_fields = false;

  _impl->receiver = NDIlib_recv_create_v3(&desc);
  if (!_impl->receiver) {
    PH_LOG_WARN("PhantomNDI: could not receive '{}'", resolvedName);
    return false;
  }
  _impl->sourceName = resolvedName;
  _impl->thread =
      std::jthread([this](std::stop_token stop) { _impl->captureLoop(stop); });
  PH_LOG_INFO("PhantomNDI: receiving '{}'", resolvedName);
  return true;
}

void PhNdiReceiver::close() {
  if (!_impl)
    return;
  // The thread reads through the receiver, so it stops before the receiver
  // goes.
  if (_impl->thread.joinable()) {
    _impl->thread.request_stop();
    _impl->thread.join();
  }
  if (_impl->receiver) {
    NDIlib_recv_destroy(_impl->receiver);
    _impl->receiver = nullptr;
  }
  std::lock_guard lock(_impl->frameMutex);
  _impl->latest = {};
}

bool PhNdiReceiver::isReceiving() const { return _impl->receiver != nullptr; }

uint64_t PhNdiReceiver::frameCount() const {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->frameCount;
}

PhVideoFrame PhNdiReceiver::acquireFrame() {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->latest;
}

int PhNdiReceiver::readAudio(float *out, int frames, int channels) {
  if (!out || frames <= 0 || channels <= 0)
    return 0;
  std::lock_guard lock(_impl->audioMutex);
  if (_impl->audioChannels <= 0)
    return 0;
  const int available =
      static_cast<int>(_impl->audio.size()) / _impl->audioChannels;
  const int count = std::min(available, frames);
  for (int f = 0; f < count; ++f)
    for (int c = 0; c < channels; ++c) {
      // Fewer channels arriving than asked for: repeat the last one rather
      // than leave silence in the extra speakers.
      const int source = std::min(c, _impl->audioChannels - 1);
      out[static_cast<size_t>(f) * channels + c] =
          _impl->audio[static_cast<size_t>(f) * _impl->audioChannels + source];
    }
  _impl->audio.erase(_impl->audio.begin(),
                     _impl->audio.begin() +
                         static_cast<size_t>(count) * _impl->audioChannels);
  return count;
}

int PhNdiReceiver::audioSampleRate() const { return _impl->audioRate; }
