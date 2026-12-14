#include "PhNdiOutputTarget.hpp"

#include <core/PhFrameStamp.hpp>
#include <core/PhLog.hpp>
#include <device/sensor/PhSensors.hpp>
#include "PhNdiIdentity.hpp"
#include "PhNdiRuntime.hpp" // pulls in the SDK headers with their prerequisites

#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

struct PhNdiOutputTarget::Impl {
  std::string streamName;
  NDIlib_send_instance_t sender = nullptr;
  std::string identity; // the connection metadata naming this sender

  // NDI wants planar float; the mixer produces interleaved. Sender thread.
  std::vector<float> planar;

  // NDIlib_send_get_no_connections talks to the same instance the sender thread
  // is inside, so the count is taken there and only read here.
  std::atomic<int> receivers{0};

  // The timecode each frame carries; none, NDI makes one up.
  std::mutex timecodeMutex;
  std::shared_ptr<PhTimecodeSensor> timecode;

  // NDI's timecode is in 100 ns units: the label of the frame going out now.
  int64_t timecodeNow() {
    std::shared_ptr<PhTimecodeSensor> source;
    {
      std::lock_guard lock(timecodeMutex);
      source = timecode;
    }
    const auto at =
        source ? phTimecodeAt(*source, PhFrameStamp::now()) : std::nullopt;
    if (!at)
      return NDIlib_send_timecode_synthesize;
    return std::llround(at->frame.timecode.toSeconds() * 1e7);
  }
};

void PhNdiOutputTarget::setTimecodeSource(
    std::shared_ptr<PhSensorOf<PhTimecodeFrame>> source) {
  std::lock_guard lock(_impl->timecodeMutex);
  _impl->timecode = std::move(source);
}

// Sending happens on the readback's sender thread, not the caller's:
// clock_video makes the send sleep until the frame is due, which measured
// 16.15 ms per frame on the main thread -- the editor's UI ran at the stream's
// frame rate.
//
// The rate assumed until the scene gives one is 60: what the stream tells
// receivers it runs at. ⚠️ This is not decoration: clock_video paces the sender
// thread to the rate declared *in the frame*, so claiming 60 for a scene
// rendering at 30 makes the thread wait for frames that are not coming, and
// claiming 30 for a scene at 60 throttles it below what it could send.
PhNdiOutputTarget::PhNdiOutputTarget(const std::string &streamName, int width,
                                     int height)
    : PhReadbackOutputTarget("PhNdiSend", width > 0 ? width : 1280,
                             height > 0 ? height : 720, {60, 1}),
      _impl(std::make_unique<Impl>()) {
  _impl->streamName = streamName.empty() ? "Phantom" : streamName;
}

PhNdiOutputTarget::~PhNdiOutputTarget() { close(); }

bool PhNdiOutputTarget::available() { return PhNdiRuntime::available(); }

bool PhNdiOutputTarget::openOutput() {
  if (!PhNdiRuntime::available()) {
    PH_LOG_ERROR("PhantomNDI: cannot send -- {}", PhNdiRuntime::error());
    return false;
  }

  NDIlib_send_create_t desc;
  desc.p_ndi_name = _impl->streamName.c_str();
  desc.p_groups = nullptr;
  // Video clocks the sender: frames are submitted from one thread, and clocking
  // both would have the two rate-limit each other.
  desc.clock_video = true;
  desc.clock_audio = false;

  _impl->sender = NDIlib_send_create(&desc);
  if (!_impl->sender) {
    PH_LOG_ERROR("PhantomNDI: could not create sender '{}'", _impl->streamName);
    return false;
  }
  // Said to every receiver as it connects, so one that reconnected to this
  // port looking for another sender can tell (PhNdiIdentity.hpp).
  if (const NDIlib_source_t *self = NDIlib_send_get_source_name(_impl->sender);
      self && self->p_ndi_name) {
    _impl->identity = phNdiIdentityMetadata(self->p_ndi_name);
    NDIlib_metadata_frame_t metadata;
    metadata.length = 0; // the string's own terminator
    metadata.timecode = NDIlib_send_timecode_synthesize;
    metadata.p_data = _impl->identity.data();
    NDIlib_send_add_connection_metadata(_impl->sender, &metadata);
  }
  PH_LOG_INFO("PhantomNDI: sending as '{}'", _impl->streamName);
  return true;
}

void PhNdiOutputTarget::closeOutput() {
  // The sender thread has stopped: nothing is inside this instance any more.
  if (_impl->sender) {
    NDIlib_send_destroy(_impl->sender);
    _impl->sender = nullptr;
  }
}

void PhNdiOutputTarget::sendVideo(const uint8_t *rgba, int width, int height) {
  NDIlib_video_frame_v2_t frame;
  frame.xres = width;
  frame.yres = height;
  // The composited surface is already RGBA8, which NDI takes as-is: no pixel
  // conversion anywhere on this path.
  frame.FourCC = NDIlib_FourCC_video_type_RGBA;
  // Straight through: the scene's rate is already a ratio and this field is a
  // ratio, so 60000/1001 reaches the wire as 60000/1001 -- nothing rounds.
  const PhFrameRatio rate = frameRate();
  frame.frame_rate_N = rate.numerator;
  frame.frame_rate_D = rate.denominator;
  frame.picture_aspect_ratio =
      static_cast<float>(width) / static_cast<float>(height);
  frame.frame_format_type = NDIlib_frame_format_type_progressive;
  frame.timecode = _impl->timecodeNow();
  frame.p_data = const_cast<uint8_t *>(rgba);
  frame.line_stride_in_bytes = width * 4;
  frame.p_metadata = nullptr;
  // Synchronous, not async_v2: the async form exists to keep a *rendering*
  // thread out of the send, which is what this thread already does. It also
  // keeps reading the buffer it was handed until the next call, and owning
  // that contract bought nothing once the send had a thread of its own.
  NDIlib_send_send_video_v2(_impl->sender, &frame);
  _impl->receivers.store(NDIlib_send_get_no_connections(_impl->sender, 0),
                         std::memory_order_relaxed);
}

void PhNdiOutputTarget::sendAudio(const float *interleaved, int frames,
                                  int channels, int sampleRate) {
  auto &planar = _impl->planar;
  planar.resize(static_cast<size_t>(frames) * channels);
  for (int c = 0; c < channels; ++c)
    for (int f = 0; f < frames; ++f)
      planar[static_cast<size_t>(c) * frames + f] =
          interleaved[static_cast<size_t>(f) * channels + c];

  NDIlib_audio_frame_v3_t frame;
  frame.sample_rate = sampleRate;
  frame.no_channels = channels;
  frame.no_samples = frames;
  frame.FourCC = NDIlib_FourCC_audio_type_FLTP;
  frame.p_data = reinterpret_cast<uint8_t *>(planar.data());
  frame.channel_stride_in_bytes = frames * static_cast<int>(sizeof(float));
  NDIlib_send_send_audio_v3(_impl->sender, &frame);
}

std::string PhNdiOutputTarget::describe() const {
  std::string desc = "NDI \"" + _impl->streamName + "\"";
  if (_impl->sender) {
    const int receivers = _impl->receivers.load(std::memory_order_relaxed);
    desc += receivers > 0 ? " — " + std::to_string(receivers) + " receiving"
                          : " — no receivers";
  }
  return desc;
}
