#include "PhNdiOutputTarget.hpp"
#include "PhNdiRuntime.hpp" // pulls in the SDK headers with their prerequisites
#include <PhAudioBus.hpp>
#include <PhEngine.hpp>
#include <PhGpuCommandBuffer.hpp>
#include <PhGpuDevice.hpp>
#include <PhGpuServer.hpp>
#include <PhGpuTexture.hpp>
#include <PhLog.hpp>
#include <algorithm>
#include <vector>

namespace {
// Audio is sent in blocks rather than per-frame: the tap fills at the mixer's
// pace, and taking whatever has accumulated each present keeps the two clocks
// from having to agree.
constexpr int kMaxAudioFramesPerSend = 4096;
} // namespace

struct PhNdiOutputTarget::Impl {
  PhOutputTargetParams params;
  NDIlib_send_instance_t sender = nullptr;

  // Where layers are composited before being read back.
  std::unique_ptr<PhGpuTexture> surface;
  int width = 0;
  int height = 0;

  // send_video_async_v2 keeps reading the buffer it was given until the next
  // call, so the readback alternates between two: one in flight, one being
  // filled.
  std::vector<uint8_t> pixels[2];
  int fill = 0;
  bool sentOnce = false;

  PhAudioTap *tap = nullptr;
  std::vector<float> interleaved;
  std::vector<float> planar;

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
    const size_t bytes = static_cast<size_t>(w) * h * 4;
    pixels[0].assign(bytes, 0);
    pixels[1].assign(bytes, 0);
    sentOnce = false;
    return true;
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

PhNdiOutputTarget::PhNdiOutputTarget(const PhOutputTargetParams &params)
    : _impl(std::make_unique<Impl>()) {
  _impl->params = params;
}

PhNdiOutputTarget::~PhNdiOutputTarget() { close(); }

bool PhNdiOutputTarget::available() { return PhNdiRuntime::available(); }

PhOutputTargetCaps PhNdiOutputTarget::caps() const {
  PhOutputTargetCaps caps;
  caps.acceptsAudio = true; // a stream carries sound as well as picture
  return caps;
}

bool PhNdiOutputTarget::open() {
  if (!PhNdiRuntime::available()) {
    PH_LOG_ERROR("PhantomNDI: cannot send -- {}", PhNdiRuntime::error());
    return false;
  }

  NDIlib_send_create_t desc;
  desc.p_ndi_name = _impl->params.title.c_str();
  desc.p_groups = nullptr;
  // Video clocks the sender: frames are submitted from one thread, and clocking
  // both would have the two rate-limit each other.
  desc.clock_video = true;
  desc.clock_audio = false;

  _impl->sender = NDIlib_send_create(&desc);
  if (!_impl->sender) {
    PH_LOG_ERROR("PhantomNDI: could not create sender '{}'",
                 _impl->params.title);
    return false;
  }
  PH_LOG_INFO("PhantomNDI: sending as '{}'", _impl->params.title);
  return true;
}

void PhNdiOutputTarget::close() {
  if (!_impl)
    return;
  if (_impl->sender) {
    // An async send is still reading its buffer; a null frame is the documented
    // way to wait for it before the memory goes.
    NDIlib_send_send_video_async_v2(_impl->sender, nullptr);
    NDIlib_send_destroy(_impl->sender);
    _impl->sender = nullptr;
  }
  _impl->surface.reset();
  _impl->tap = nullptr;
}

void PhNdiOutputTarget::setAudioTap(PhAudioTap *tap) { _impl->tap = tap; }

void PhNdiOutputTarget::present(PhLayerCompositor &compositor,
                                const std::vector<PhCompositeLayer> &layers) {
  if (!_impl->sender)
    return;
  auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;
  auto *device = gs->getDevice();

  const int w = _impl->params.width > 0 ? _impl->params.width : 1280;
  const int h = _impl->params.height > 0 ? _impl->params.height : 720;
  if (!_impl->ensureSurface(*device, w, h))
    return;

  auto cb = device->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return;
  if (!compositor.render(*cb, *_impl->surface, layers))
    return;

  // Pipelined: this call hands back the previous frame's pixels and issues this
  // one without waiting, so the readback overlaps the next render instead of
  // stalling the main thread on the GPU. It costs one frame of latency and
  // returns false until the pipeline has primed.
  uint8_t *destination = _impl->pixels[_impl->fill].data();
  if (!_impl->surface->download(*cb, destination, /*pipelined=*/true)) {
    _impl->sendAudio();
    return;
  }

  NDIlib_video_frame_v2_t frame;
  frame.xres = w;
  frame.yres = h;
  // The composited surface is already RGBA8, which NDI takes as-is: no pixel
  // conversion anywhere on this path.
  frame.FourCC = NDIlib_FourCC_video_type_RGBA;
  frame.frame_rate_N = 60000;
  frame.frame_rate_D = 1000;
  frame.picture_aspect_ratio = static_cast<float>(w) / static_cast<float>(h);
  frame.frame_format_type = NDIlib_frame_format_type_progressive;
  frame.timecode = NDIlib_send_timecode_synthesize;
  frame.p_data = destination;
  frame.line_stride_in_bytes = w * 4;
  frame.p_metadata = nullptr;
  NDIlib_send_send_video_async_v2(_impl->sender, &frame);
  _impl->sentOnce = true;
  // The buffer just handed over stays untouched until the next send returns it.
  _impl->fill = 1 - _impl->fill;

  _impl->sendAudio();
}

std::string PhNdiOutputTarget::describe() const {
  std::string desc = "NDI \"" + _impl->params.title + "\"";
  if (_impl->sender) {
    const int receivers = NDIlib_send_get_no_connections(_impl->sender, 0);
    desc += receivers > 0 ? " — " + std::to_string(receivers) + " receiving"
                          : " — no receivers";
  }
  return desc;
}
