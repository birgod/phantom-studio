#include "PhNdiOutputTarget.hpp"

#include <PhEngine.hpp>
#include <audio/device/PhAudioBus.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhLog.hpp>
#include <device/sensor/PhSensors.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <output/PhOutputSender.hpp>
#include "PhNdiRuntime.hpp" // pulls in the SDK headers with their prerequisites

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

namespace {
// Audio is sent in blocks rather than per-frame: the tap fills at the mixer's
// pace, and taking whatever has accumulated each present keeps the two clocks
// from having to agree.
constexpr int kMaxAudioFramesPerSend = 4096;
} // namespace

struct PhNdiOutputTarget::Impl {
  std::string streamName;
  int sendWidth = 0;
  int sendHeight = 0;
  NDIlib_send_instance_t sender = nullptr;

  // Where layers are composited before being read back.
  std::unique_ptr<PhGpuTexture> surface;
  int width = 0;
  int height = 0;

  // Sending happens here, not on the caller's thread: clock_video makes the
  // send sleep until the frame is due, which measured 16.15 ms per frame on the
  // main thread -- the editor's UI ran at the stream's frame rate.
  PhOutputSender thread;

  // Read on the sender thread, replaced on the main thread while it is parked.
  PhAudioTap *tap = nullptr;
  std::vector<float> interleaved;
  std::vector<float> planar;

  // NDIlib_send_get_no_connections talks to the same instance the sender thread
  // is inside, so the count is taken there and only read here.
  std::atomic<int> receivers{0};

  // What the stream tells receivers it runs at, as the ratio NDI's own frame
  // asks for. ⚠️ This is not decoration: clock_video paces the sender thread to
  // the rate declared *in the frame*, so claiming 60 for a scene rendering at
  // 30 makes the thread wait for frames that are not coming, and claiming 30
  // for a scene at 60 throttles it below what it could send.
  //
  // Packed into one word (numerator high, denominator low) so the sender thread
  // never reads one rate's numerator beside another's denominator.
  std::atomic<uint64_t> frameRate{(uint64_t{60} << 32) | 1};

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

  bool ensureSurface(PhGpuDevice &device, int w, int h) {
    if (surface && width == w && height == h)
      return true;
    auto texture = device.newTexture();
    texture->setFormat(PhGpuTextureFormat::RGBA8);
    texture->setSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    texture->setUsage(PhGpuTextureUsage::ColorTarget |
                      PhGpuTextureUsage::Sampler);
    if (!texture->create())
      return false;
    surface = std::move(texture);
    width = w;
    height = h;
    return true;
  }

  void sendVideo(const uint8_t *pixels, int w, int h) {
    if (!sender || !pixels)
      return;
    NDIlib_video_frame_v2_t frame;
    frame.xres = w;
    frame.yres = h;
    // The composited surface is already RGBA8, which NDI takes as-is: no pixel
    // conversion anywhere on this path.
    frame.FourCC = NDIlib_FourCC_video_type_RGBA;
    // Straight through: the scene's rate is already a ratio and this field is a
    // ratio, so 60000/1001 reaches the wire as 60000/1001 -- nothing rounds.
    const uint64_t packed = frameRate.load(std::memory_order_relaxed);
    frame.frame_rate_N = static_cast<int>(packed >> 32);
    frame.frame_rate_D = static_cast<int>(packed & 0xffffffffu);
    frame.picture_aspect_ratio = static_cast<float>(w) / static_cast<float>(h);
    frame.frame_format_type = NDIlib_frame_format_type_progressive;
    frame.timecode = timecodeNow();
    frame.p_data = const_cast<uint8_t *>(pixels);
    frame.line_stride_in_bytes = w * 4;
    frame.p_metadata = nullptr;
    // Synchronous, not async_v2: the async form exists to keep a *rendering*
    // thread out of the send, which is what this thread already does. It also
    // keeps reading the buffer it was handed until the next call, and owning
    // that contract bought nothing once the send had a thread of its own.
    NDIlib_send_send_video_v2(sender, &frame);
    receivers.store(NDIlib_send_get_no_connections(sender, 0),
                    std::memory_order_relaxed);
  }

  void sendAudio() {
    if (!tap || !sender)
      return;
    const int channels = tap->channels();
    if (channels <= 0)
      return;
    const int frames = std::min(tap->available(), kMaxAudioFramesPerSend);
    if (frames <= 0)
      return;

    interleaved.resize(static_cast<size_t>(frames) * channels);
    const int got = tap->read(interleaved.data(), frames);
    if (got <= 0)
      return;

    // NDI wants planar float; the mixer produces interleaved.
    planar.resize(static_cast<size_t>(got) * channels);
    for (int c = 0; c < channels; ++c)
      for (int f = 0; f < got; ++f)
        planar[static_cast<size_t>(c) * got + f] =
            interleaved[static_cast<size_t>(f) * channels + c];

    NDIlib_audio_frame_v3_t frame;
    frame.sample_rate = tap->sampleRate();
    frame.no_channels = channels;
    frame.no_samples = got;
    frame.FourCC = NDIlib_FourCC_audio_type_FLTP;
    frame.p_data = reinterpret_cast<uint8_t *>(planar.data());
    frame.channel_stride_in_bytes = got * static_cast<int>(sizeof(float));
    NDIlib_send_send_audio_v3(sender, &frame);
  }
};

void PhNdiOutputTarget::setTimecodeSource(
    std::shared_ptr<PhSensorOf<PhTimecodeFrame>> source) {
  std::lock_guard lock(_impl->timecodeMutex);
  _impl->timecode = std::move(source);
}

PhNdiOutputTarget::PhNdiOutputTarget(const std::string &streamName, int width,
                                     int height)
    : _impl(std::make_unique<Impl>()) {
  _impl->streamName = streamName.empty() ? "Phantom" : streamName;
  _impl->sendWidth = width;
  _impl->sendHeight = height;
}

PhNdiOutputTarget::~PhNdiOutputTarget() { close(); }

bool PhNdiOutputTarget::available() { return PhNdiRuntime::available(); }

PhOutputTargetCaps PhNdiOutputTarget::caps() const {
  PhOutputTargetCaps caps;
  caps.acceptsAudio = true; // a stream carries sound as well as picture
  // A stream has no window to present on the application thread, and on the
  // output worker the server composites under the GPU render lock -- which a
  // read of the runtimes' canvas textures needs (see PhOutputTarget::present).
  caps.requiresMainThread = false;
  return caps;
}

bool PhNdiOutputTarget::open() {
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
  auto *impl = _impl.get();
  _impl->thread.start(
      "PhNdiSend",
      [impl](const uint8_t *pixels, int w, int h) {
        impl->sendVideo(pixels, w, h);
      },
      [impl] { impl->sendAudio(); });

  PH_LOG_INFO("PhantomNDI: sending as '{}'", _impl->streamName);
  return true;
}

void PhNdiOutputTarget::close() {
  if (!_impl)
    return;
  // Joins first: the thread is inside this sender instance, and the buffers it
  // reads belong to it.
  _impl->thread.stop();
  if (_impl->sender) {
    NDIlib_send_destroy(_impl->sender);
    _impl->sender = nullptr;
  }
  _impl->surface.reset();
  _impl->tap = nullptr;
}

void PhNdiOutputTarget::setFrameRate(PhFrameRatio ratio) {
  if (ratio.numerator <= 0 || ratio.denominator <= 0)
    return;
  _impl->frameRate.store((static_cast<uint64_t>(ratio.numerator) << 32) |
                             static_cast<uint32_t>(ratio.denominator),
                         std::memory_order_relaxed);
}

void PhNdiOutputTarget::setAudioTap(PhAudioTap *tap) {
  // The tap is read on the sender thread and destroyed by the caller right
  // after this returns null, so the swap waits for a send in progress.
  _impl->thread.withSenderParked([this, tap] { _impl->tap = tap; });
}

void PhNdiOutputTarget::present(PhOutputCompositor &compositor,
                                const std::vector<PhOutputFeed> &layers) {
  if (!_impl->sender)
    return;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;
  auto *device = gs->getDevice();

  const int w = _impl->sendWidth > 0 ? _impl->sendWidth : 1280;
  const int h = _impl->sendHeight > 0 ? _impl->sendHeight : 720;
  if (!_impl->ensureSurface(*device, w, h))
    return;

  // Give back what the sender has finished reading before asking for more: the
  // mapping is undone here because it was made here.
  _impl->thread.collectReleased(
      [this](uint32_t slot) { _impl->surface->releaseBorrowed(slot); });

  // Every slot still held means the stream is behind the scene. Skipping the
  // frame is the answer -- and skipping it before compositing means not paying
  // for a picture nothing can take.
  if (!_impl->surface->canDownloadBorrowed())
    return;

  auto cb = device->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return;
  if (!compositor.render(*cb, *_impl->surface, layers))
    return;

  // Borrowed, not copied: the pixels stay in the transfer buffer the GPU wrote
  // them into and the sender reads them there, so the 8 MB copy this used to
  // make on the main thread is not made anywhere. Invalid while the pipeline
  // primes.
  const auto frame = _impl->surface->downloadBorrowed(*cb);
  if (frame.isValid())
    _impl->thread.submit(frame.pixels, w, h, frame.slot);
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
