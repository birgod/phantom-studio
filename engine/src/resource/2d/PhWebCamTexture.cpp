#include "PhWebCamTexture.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhGpuTexture.hpp"
#include "PhGraphicsServer.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_camera.h>
#include <chrono>
#include <cstring>
#include <format>
#include <libyuv/convert_argb.h>
#include <libyuv/convert_from_argb.h>
#include <thread>
#include <vector>

// ── Helpers ──────────────────────────────────────────────────────────────────

static std::string formatSpecToKey(const SDL_CameraSpec &spec) {
  int fps = spec.framerate_denominator > 0
                ? spec.framerate_numerator / spec.framerate_denominator
                : 0;
  return std::format("{}x{} {} {}fps", spec.width, spec.height,
                     SDL_GetPixelFormatName(spec.format), fps);
}

static SDL_CameraID findCameraByName(const std::string &name) {
  int count = 0;
  SDL_CameraID *cameras = SDL_GetCameras(&count);
  if (!cameras)
    return 0;

  SDL_CameraID found = 0;
  for (int i = 0; i < count; ++i) {
    const char *camName = SDL_GetCameraName(cameras[i]);
    if (camName && name == camName) {
      found = cameras[i];
      break;
    }
  }
  if (!found && count > 0)
    found = cameras[0];

  SDL_free(cameras);
  return found;
}

static size_t surfaceDataSize(const SDL_Surface &surface) {
  if (surface.format == SDL_PIXELFORMAT_MJPG)
    return static_cast<size_t>(surface.pitch);
  return static_cast<size_t>(surface.pitch) * surface.h;
}

static bool convertFrameToRgba(const SDL_Surface &frame,
                               std::vector<uint8_t> &rgbaBuffer) {
  const int w = frame.w;
  const int h = frame.h;
  if (w <= 0 || h <= 0 || !frame.pixels)
    return false;

  const auto *src = static_cast<const uint8_t *>(frame.pixels);
  const int rgbaStride = w * 4;
  rgbaBuffer.resize(static_cast<size_t>(rgbaStride) * h);

  if (frame.format == SDL_PIXELFORMAT_RGBA32) {
    const size_t rowBytes = static_cast<size_t>(rgbaStride);
    for (int y = 0; y < h; ++y)
      std::memcpy(rgbaBuffer.data() + y * rowBytes, src + y * frame.pitch,
                  rowBytes);
    return true;
  }

  std::vector<uint8_t> argbBuffer(static_cast<size_t>(rgbaStride) * h);
  int result = -1;
  bool handledByLibyuv = true;

  switch (frame.format) {
  case SDL_PIXELFORMAT_MJPG:
    result = libyuv::MJPGToARGB(src, surfaceDataSize(frame), argbBuffer.data(),
                                rgbaStride, w, h, w, h);
    break;
  case SDL_PIXELFORMAT_YUY2:
    result = libyuv::YUY2ToARGB(src, frame.pitch, argbBuffer.data(), rgbaStride,
                                w, h);
    break;
  case SDL_PIXELFORMAT_UYVY:
    result = libyuv::UYVYToARGB(src, frame.pitch, argbBuffer.data(), rgbaStride,
                                w, h);
    break;
  default:
    handledByLibyuv = false;
    break;
  }

  if (result == 0) {
    return libyuv::ARGBToRGBA(argbBuffer.data(), rgbaStride, rgbaBuffer.data(),
                              rgbaStride, w, h) == 0;
  }
  if (handledByLibyuv)
    return false;

  SDL_Surface *rgba = SDL_ConvertSurface(const_cast<SDL_Surface *>(&frame),
                                         SDL_PIXELFORMAT_RGBA32);
  if (!rgba)
    return false;

  const size_t rowBytes = static_cast<size_t>(rgbaStride);
  auto *rgbaSrc = static_cast<const uint8_t *>(rgba->pixels);
  for (int y = 0; y < h; ++y)
    std::memcpy(rgbaBuffer.data() + y * rowBytes, rgbaSrc + y * rgba->pitch,
                rowBytes);
  SDL_DestroySurface(rgba);
  return true;
}

// ── Impl ─────────────────────────────────────────────────────────────────────

struct PhWebCamTexture::Impl {
  std::string deviceName;
  std::string formatKey;

  SDL_Camera *camera{nullptr};
  std::atomic<bool> capturing{false};
  std::atomic<bool> permissionGranted{false};

  std::thread captureThread;
  std::atomic<bool> running{false};

  std::mutex frameMutex;
  std::shared_ptr<PhImage> pendingBuffer;
  std::atomic<bool> frameReady{false};

  std::shared_ptr<PhImage> uploadBuffer;
  std::vector<uint8_t> rgbaBuffer;

  std::mutex lifecycleMutex;
};

// ── Constructor / destructor ──────────────────────────────────────────────────

PhWebCamTexture::PhWebCamTexture() : _impl(std::make_unique<Impl>()) {}

PhWebCamTexture::~PhWebCamTexture() { disabled(); }

// ── Device / format selection ─────────────────────────────────────────────────

void PhWebCamTexture::setDeviceName(const std::string &name) {
  _impl->deviceName = name;
}

std::string PhWebCamTexture::getDeviceName() const { return _impl->deviceName; }

void PhWebCamTexture::setFormatKey(const std::string &key) {
  _impl->formatKey = key;
}

std::string PhWebCamTexture::getFormatKey() const { return _impl->formatKey; }

// ── Options providers (called by property editor) ─────────────────────────────

std::string PhWebCamTexture::getDeviceListStr() const {
  SDL_InitSubSystem(SDL_INIT_CAMERA);

  int count = 0;
  SDL_CameraID *cameras = SDL_GetCameras(&count);
  if (!cameras)
    return {};

  std::string result;
  for (int i = 0; i < count; ++i) {
    const char *name = SDL_GetCameraName(cameras[i]);
    if (name) {
      if (!result.empty())
        result += '\n';
      result += name;
    }
  }
  SDL_free(cameras);
  return result;
}

std::string PhWebCamTexture::getFormatListStr() const {
  SDL_InitSubSystem(SDL_INIT_CAMERA);

  SDL_CameraID id = findCameraByName(_impl->deviceName);
  if (!id)
    return {};

  int count = 0;
  SDL_CameraSpec **specs = SDL_GetCameraSupportedFormats(id, &count);
  if (!specs)
    return {};

  std::string result;
  for (int i = 0; i < count; ++i) {
    if (!result.empty())
      result += '\n';
    result += formatSpecToKey(*specs[i]);
  }
  SDL_free(specs);
  return result;
}

// ── State queries ─────────────────────────────────────────────────────────────

bool PhWebCamTexture::isCapturing() const { return _impl->capturing.load(); }

bool PhWebCamTexture::hasPermission() const {
  return _impl->permissionGranted.load();
}

// ── Lifecycle ─────────────────────────────────────────────────────────────────

void PhWebCamTexture::enabled() {
  std::lock_guard lifecycleLock(_impl->lifecycleMutex);
  if (_impl->capturing.load())
    return;

  SDL_InitSubSystem(SDL_INIT_CAMERA);

  SDL_CameraID id = findCameraByName(_impl->deviceName);
  if (!id)
    return;

  // Resolve requested spec from format key
  SDL_CameraSpec requestedSpec{};
  bool specFound = false;

  if (!_impl->formatKey.empty()) {
    int count = 0;
    SDL_CameraSpec **specs = SDL_GetCameraSupportedFormats(id, &count);
    if (specs) {
      for (int i = 0; i < count && !specFound; ++i) {
        if (formatSpecToKey(*specs[i]) == _impl->formatKey) {
          requestedSpec = *specs[i];
          specFound = true;
        }
      }
      SDL_free(specs);
    }
  }

  _impl->camera = SDL_OpenCamera(id, specFound ? &requestedSpec : nullptr);
  if (!_impl->camera)
    return;

  _impl->capturing = true;
  _impl->running = true;
  _impl->captureThread = std::thread(&PhWebCamTexture::captureLoop, this);
}

void PhWebCamTexture::disabled() {
  std::unique_lock lifecycleLock(_impl->lifecycleMutex);
  if (!_impl->capturing.load())
    return;

  _impl->running = false;

  if (_impl->captureThread.joinable()) {
    lifecycleLock.unlock();
    _impl->captureThread.join();
    lifecycleLock.lock();
  }

  if (_impl->camera) {
    SDL_CloseCamera(_impl->camera);
    _impl->camera = nullptr;
  }

  _impl->capturing = false;
  _impl->permissionGranted = false;
  _impl->frameReady = false;
}

// ── Capture thread ────────────────────────────────────────────────────────────

void PhWebCamTexture::captureLoop() {
  while (_impl->running.load()) {
    SDL_Camera *camera = _impl->camera;
    if (!camera)
      break;

    // Check for explicit denial first (safe to call without event pump)
    auto state = SDL_GetCameraPermissionState(camera);
    if (state == SDL_CAMERA_PERMISSION_STATE_DENIED) {
      _impl->running = false;
      break;
    }

    // Attempt to acquire a frame regardless of permission state.
    // On Linux (V4L2) SDL auto-approves cameras but dispatches the approval
    // event via SDL_PollEvent, which is not called in this Qt-based app.
    // Trying to acquire frames directly works because V4L2 doesn't require
    // OS-level permission dialogs.
    Uint64 timestampNS = 0;
    SDL_Surface *frame = SDL_AcquireCameraFrame(camera, &timestampNS);
    if (!frame) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      continue;
    }

    _impl->permissionGranted = true;

    const int w = frame->w;
    const int h = frame->h;
    if (!convertFrameToRgba(*frame, _impl->rgbaBuffer)) {
      SDL_ReleaseCameraFrame(camera, frame);
      continue;
    }
    SDL_ReleaseCameraFrame(camera, frame);

    {
      std::lock_guard lock(_impl->frameMutex);

      if (!_impl->pendingBuffer || _impl->pendingBuffer->width() != w ||
          _impl->pendingBuffer->height() != h) {
        _impl->pendingBuffer =
            std::make_shared<PhImage>(w, h, PhImage::Format::RGBA8);
      }

      std::memcpy(_impl->pendingBuffer->data(), _impl->rgbaBuffer.data(),
                  _impl->rgbaBuffer.size());
      _impl->frameReady = true;
    }
  }
}

// ── GPU update (main thread) ──────────────────────────────────────────────────

void PhWebCamTexture::update() {
  if (!_impl->frameReady.load())
    return;

  {
    std::lock_guard lock(_impl->frameMutex);
    if (!_impl->pendingBuffer)
      return;

    const int w = _impl->pendingBuffer->width();
    const int h = _impl->pendingBuffer->height();

    if (!_impl->uploadBuffer || _impl->uploadBuffer->width() != w ||
        _impl->uploadBuffer->height() != h) {
      _impl->uploadBuffer =
          std::make_shared<PhImage>(w, h, PhImage::Format::RGBA8);
    }

    std::memcpy(_impl->uploadBuffer->data(), _impl->pendingBuffer->data(),
                _impl->uploadBuffer->totalBytes());
    _impl->frameReady = false;
  }

  if (!isGpuReady()) {
    setImage(_impl->uploadBuffer);
    prepareGpuResources();
    return;
  }

  PhGpuTexture *gpuTex = getGpuTexture();
  if (!gpuTex)
    return;

  auto *gs = PhEngine::getInstance().getServer<PhGraphicsServer>();
  if (!gs || !gs->getDevice())
    return;

  auto cmdBuffer = gs->getDevice()->acquireCommandBuffer();
  if (!cmdBuffer)
    return;

  auto currentImage = getImage();
  if (currentImage &&
      currentImage->totalBytes() == _impl->uploadBuffer->totalBytes()) {
    std::memcpy(currentImage->data(), _impl->uploadBuffer->data(),
                currentImage->totalBytes());
    gpuTex->uploadFromImage(*cmdBuffer, *currentImage);
  } else {
    gpuTex->uploadFromImage(*cmdBuffer, *_impl->uploadBuffer);
  }

  cmdBuffer->submit();
  incrementVersion();
}

// ── Reflection ────────────────────────────────────────────────────────────────

PH_REGISTRATION {
  PhType<PhWebCamTexture>("PhWebCamTexture")
      .constructor<>()
      .base_class<PhTexture>()
      .method("getDeviceListStr", &PhWebCamTexture::getDeviceListStr)
      .method("getFormatListStr", &PhWebCamTexture::getFormatListStr)
      .method("update", &PhWebCamTexture::update)
      .property("deviceName", &PhWebCamTexture::getDeviceName,
                &PhWebCamTexture::setDeviceName)
      .property_meta("options_method", "getDeviceListStr")
      .property("formatKey", &PhWebCamTexture::getFormatKey,
                &PhWebCamTexture::setFormatKey)
      .property_meta("options_method", "getFormatListStr")
      .readonly_property("isCapturing", &PhWebCamTexture::isCapturing)
      .readonly_property("hasPermission", &PhWebCamTexture::hasPermission);
}
