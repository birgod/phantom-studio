#include "PhSpoutOutputTarget.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include "PhSpoutBridge.hpp"

#include <mutex>

#include <SpoutDX.h>

using Microsoft::WRL::ComPtr;

namespace {

// What every Spout receiver can open, DirectX 9 and OpenGL ones included --
// and a format the engine composites into as readily as RGBA.
constexpr DXGI_FORMAT kSenderFormat = DXGI_FORMAT_B8G8R8A8_UNORM;

} // namespace

struct PhSpoutOutputTarget::Impl {
  std::string requestedName;
  int width = 0;
  int height = 0;

  ComPtr<ID3D11Device> device;
  spoutDX spout;
  bool open = false;
  // Made on the first present, at the size frames go out at.
  std::unique_ptr<PhSpoutBridge> bridge;

  // What receivers actually see it as -- Spout appends "_1" to a name already
  // in use. Written on the presenting thread, read by describe() on another.
  mutable std::mutex nameMutex;
  std::string sentName;
};

PhSpoutOutputTarget::PhSpoutOutputTarget(const std::string &senderName,
                                         int width, int height)
    : _impl(std::make_unique<Impl>()) {
  _impl->requestedName = senderName.empty() ? "Phantom" : senderName;
  _impl->width = width > 0 ? width : 1920;
  _impl->height = height > 0 ? height : 1080;
}

PhSpoutOutputTarget::~PhSpoutOutputTarget() { close(); }

bool PhSpoutOutputTarget::available() { return PhSpoutD3D11::available(); }

PhOutputTargetCaps PhSpoutOutputTarget::caps() const {
  PhOutputTargetCaps caps;
  // No window to present on the application thread. On the output worker the
  // server composites under the GPU render lock, which reading the runtimes'
  // canvas textures needs (see PhOutputTarget::present).
  caps.requiresMainThread = false;
  return caps;
}

bool PhSpoutOutputTarget::open() {
  if (!PhSpoutD3D11::available()) {
    PH_LOG_ERROR("PhantomSpout: cannot send -- {}",
                 PhSpoutD3D11::unavailableReason());
    return false;
  }
  _impl->device = PhSpoutD3D11::createDevice();
  if (!_impl->device)
    return false;
  // Our device: the shared texture has to be on the engine's adapter, and
  // SpoutDX left to itself makes a device wherever it likes.
  _impl->spout.OpenDirectX11(_impl->device.Get());
  _impl->spout.SetSenderName(_impl->requestedName.c_str());
  _impl->open = true;
  // The sender itself appears with the first frame, which is when its size is
  // known for certain.
  return true;
}

void PhSpoutOutputTarget::close() {
  if (!_impl || !_impl->open)
    return;
  _impl->spout.ReleaseSender();
  _impl->bridge.reset();
  _impl->spout.CloseDirectX11();
  _impl->device.Reset();
  _impl->open = false;
  std::lock_guard lock(_impl->nameMutex);
  _impl->sentName.clear();
}

void PhSpoutOutputTarget::present(PhOutputCompositor &compositor,
                                  const std::vector<PhOutputFeed> &layers) {
  if (!_impl->open)
    return;
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;
  auto *device = gs->getDevice();

  const auto w = static_cast<uint32_t>(_impl->width);
  const auto h = static_cast<uint32_t>(_impl->height);
  if (!_impl->bridge) {
    _impl->bridge = PhSpoutBridge::create(
        _impl->device.Get(), w, h, kSenderFormat,
        PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
    if (!_impl->bridge)
      return;
  }
  PhSpoutBridge &bridge = *_impl->bridge;

  // Composited straight into the bridge: it is a render target the engine
  // opened, so there is no surface of our own to copy out of.
  auto cb = device->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return;
  if (!compositor.render(*cb, bridge.engine(), layers))
    return;
  // SDL takes the keyed mutex around this submission, so Direct3D 11 work
  // queued after our lock below runs after the composite has.
  if (!bridge.engine().submitWrite(*cb))
    return;

  if (!bridge.lock())
    return; // the frame is dropped; the next one tries again
  // SendTexture creates the sender on the first call, takes the sender's own
  // mutex against receivers copying, copies, and signals a new frame.
  _impl->spout.SendTexture(bridge.d3d11());
  bridge.unlock();

  std::lock_guard lock(_impl->nameMutex);
  if (_impl->sentName.empty() && _impl->spout.IsInitialized()) {
    _impl->sentName = _impl->spout.GetName();
    PH_LOG_INFO("PhantomSpout: sending as '{}' ({}x{})", _impl->sentName, w, h);
  }
}

std::string PhSpoutOutputTarget::describe() const {
  std::lock_guard lock(_impl->nameMutex);
  return "Spout \"" +
         (_impl->sentName.empty() ? _impl->requestedName : _impl->sentName) +
         "\"";
}
