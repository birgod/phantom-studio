#include "PhSyphonOutputTarget.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include "PhSyphonSurface.hpp"

#include <mutex>

#import <Syphon/SyphonServerBase.h>
#import <Syphon/SyphonSubclassing.h>

struct PhSyphonOutputTarget::Impl {
  std::string name;
  int width = 0;
  int height = 0;

  // present() runs on the output worker with no server lock held, so it and
  // close() keep each other out with this (see
  // PhOutputTargetCaps::selfSynchronized).
  std::mutex presentMutex;
  SyphonServerBase *server = nil;
  // The server's surface and the engine's texture over it. Made on the first
  // present; the server only replaces the surface when the size changes, which
  // for a target means never.
  IOSurfaceRef surface = nullptr;
  std::unique_ptr<PhGpuTexture> texture;

  void releaseSurface() {
    texture.reset();
    if (surface)
      CFRelease(surface);
    surface = nullptr;
  }
};

PhSyphonOutputTarget::PhSyphonOutputTarget(const std::string &serverName,
                                           int width, int height)
    : _impl(std::make_unique<Impl>()) {
  _impl->name = serverName.empty() ? "Phantom" : serverName;
  _impl->width = width > 0 ? width : 1920;
  _impl->height = height > 0 ? height : 1080;
}

PhSyphonOutputTarget::~PhSyphonOutputTarget() { close(); }

bool PhSyphonOutputTarget::available() { return PhSyphonSurface::available(); }

PhOutputTargetCaps PhSyphonOutputTarget::caps() const {
  PhOutputTargetCaps caps;
  // No window to present on the application thread, and a wait for the GPU in
  // every present that is better spent outside the render lock.
  caps.requiresMainThread = false;
  caps.selfSynchronized = true;
  return caps;
}

bool PhSyphonOutputTarget::open() {
  if (!PhSyphonSurface::available()) {
    PH_LOG_ERROR("PhantomSyphon: cannot serve -- {}",
                 PhSyphonSurface::unavailableReason());
    return false;
  }
  std::lock_guard lock(_impl->presentMutex);
  @autoreleasepool {
    // Announced to every client on this computer from here on, with no frame
    // until the first present: Syphon clients wait for one.
    _impl->server = [[SyphonServerBase alloc]
        initWithName:[NSString stringWithUTF8String:_impl->name.c_str()]
             options:nil];
  }
  if (!_impl->server) {
    PH_LOG_ERROR("PhantomSyphon: could not start server '{}'", _impl->name);
    return false;
  }
  PH_LOG_INFO("PhantomSyphon: serving as '{}' ({}x{})", _impl->name,
              _impl->width, _impl->height);
  return true;
}

void PhSyphonOutputTarget::close() {
  if (!_impl)
    return;
  std::lock_guard lock(_impl->presentMutex);
  if (!_impl->server)
    return;
  @autoreleasepool {
    // Retires it from every client's list; a client showing it keeps the last
    // frame, as the surface is theirs as much as ours.
    [_impl->server stop];
    _impl->server = nil;
  }
  _impl->releaseSurface();
}

void PhSyphonOutputTarget::present(PhOutputCompositor &compositor,
                                   const std::vector<PhOutputFeed> &layers) {
  std::lock_guard presentLock(_impl->presentMutex);
  if (!_impl->server)
    return;
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;
  auto *device = gs->getDevice();

  @autoreleasepool {
    // The surface clients are told to read: the one there is, or a new one at
    // this size, retained for us either way.
    IOSurfaceRef surface =
        [_impl->server newSurfaceForWidth:static_cast<size_t>(_impl->width)
                                   height:static_cast<size_t>(_impl->height)
                                  options:nil];
    if (!surface)
      return;
    if (surface == _impl->surface) {
      CFRelease(surface);
    } else {
      _impl->releaseSurface();
      _impl->surface = surface;
      _impl->texture = PhSyphonSurface::open(
          surface, PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
    }
    if (!_impl->texture)
      return;
    PhGpuTexture &texture = *_impl->texture;

    {
      // ⚠️ Recorded and submitted under the render lock: the layers are canvas
      // masters other threads keep drawing (see PhOutputTarget::present).
      std::lock_guard gpuLock(PhGpuServer::renderMutex());
      auto cb = device->acquireCommandBuffer();
      if (!cb || !cb->isValid())
        return;
      // Composited straight into the surface: it is a render target the
      // engine opened, so there is nothing of our own to copy out of.
      if (!compositor.render(*cb, texture, layers))
        return;
      if (!texture.submitWrite(*cb))
        return;
    }

    // Clients read the surface as soon as they hear of a frame, and nothing
    // orders their reads after our writes but this.
    texture.waitForWrite();
    [_impl->server publish];
  }
}

std::string PhSyphonOutputTarget::describe() const {
  return "Syphon \"" + _impl->name + "\"";
}
