#include "PhWebCamTextureResource.hpp"
#include "PhImage.hpp"
#include "PhLogger.hpp"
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

static std::string formatSpecToKey(const SDL_CameraSpec &spec) {
  int fps = spec.framerate_denominator > 0
                ? spec.framerate_numerator / spec.framerate_denominator
                : 0;
  return std::format("{}x{} {} {}fps", spec.width, spec.height,
                     SDL_GetPixelFormatName(spec.format), fps);
}

static bool isPreferredCameraFormat(SDL_PixelFormat format) {
  switch (format) {
  case SDL_PIXELFORMAT_MJPG:
  case SDL_PIXELFORMAT_YUY2:
  case SDL_PIXELFORMAT_UYVY:
  case SDL_PIXELFORMAT_YVYU:
  case SDL_PIXELFORMAT_RGBA32:
    return true;
  default:
    return false;
  }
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

static void convertYvyuToYuy2(const uint8_t *src, int srcPitch, uint8_t *dst,
                              int dstPitch, int width, int height) {
  const int pairCount = width / 2;
  for (int y = 0; y < height; ++y) {
    const uint8_t *srcRow = src + static_cast<size_t>(y) * srcPitch;
    uint8_t *dstRow = dst + static_cast<size_t>(y) * dstPitch;
    for (int x = 0; x < pairCount; ++x) {
      dstRow[x * 4 + 0] = srcRow[x * 4 + 0];
      dstRow[x * 4 + 1] = srcRow[x * 4 + 3];
      dstRow[x * 4 + 2] = srcRow[x * 4 + 2];
      dstRow[x * 4 + 3] = srcRow[x * 4 + 1];
    }
  }
}

static void forceOpaqueAlpha(std::vector<uint8_t> &rgbaBuffer) {
  for (size_t i = 3; i < rgbaBuffer.size(); i += 4)
    rgbaBuffer[i] = 255;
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
    forceOpaqueAlpha(rgbaBuffer);
    return true;
  }

  std::vector<uint8_t> argbBuffer(static_cast<size_t>(rgbaStride) * h);
  int result = -1;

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
  case SDL_PIXELFORMAT_YVYU: {
    std::vector<uint8_t> yuy2Buffer(static_cast<size_t>(w) * h * 2);
    convertYvyuToYuy2(src, frame.pitch, yuy2Buffer.data(), w * 2, w, h);
    result = libyuv::YUY2ToARGB(yuy2Buffer.data(), w * 2, argbBuffer.data(),
                                rgbaStride, w, h);
    break;
  }
  default:
    break;
  }

  if (result == 0) {
    if (libyuv::ARGBToABGR(argbBuffer.data(), rgbaStride, rgbaBuffer.data(),
                           rgbaStride, w, h) != 0)
      return false;
    forceOpaqueAlpha(rgbaBuffer);
    return true;
  }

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
  forceOpaqueAlpha(rgbaBuffer);
  return true;
}

struct PhWebCamTextureResource::Impl {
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

PhWebCamTextureResource::PhWebCamTextureResource()
    : _impl(std::make_unique<Impl>()) {}

PhWebCamTextureResource::~PhWebCamTextureResource() { disable(); }

void PhWebCamTextureResource::setDeviceName(const std::string &name) {
  const bool restart = isEnabled();
  if (restart)
    onDisable();
  {
    std::lock_guard lifecycleLock(_impl->lifecycleMutex);
    _impl->deviceName = name;
  }
  if (restart)
    onEnable();
}

std::string PhWebCamTextureResource::getDeviceName() const {
  return _impl->deviceName;
}

void PhWebCamTextureResource::setFormatKey(const std::string &key) {
  const bool restart = isEnabled();
  if (restart)
    onDisable();
  {
    std::lock_guard lifecycleLock(_impl->lifecycleMutex);
    _impl->formatKey = key;
  }
  if (restart)
    onEnable();
}

std::string PhWebCamTextureResource::getFormatKey() const {
  return _impl->formatKey;
}

std::string PhWebCamTextureResource::getDeviceListStr() const {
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

std::string PhWebCamTextureResource::getFormatListStr() const {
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

bool PhWebCamTextureResource::isCapturing() const {
  return _impl->capturing.load();
}

bool PhWebCamTextureResource::hasPermission() const {
  return _impl->permissionGranted.load();
}

std::shared_ptr<PhImage> PhWebCamTextureResource::acquireFrame() const {
  std::lock_guard lock(_impl->frameMutex);
  if (!_impl->pendingBuffer || !_impl->pendingBuffer->isValid())
    return nullptr;
  const PhImage &src = *_impl->pendingBuffer;
  auto copy =
      std::make_shared<PhImage>(src.width(), src.height(), src.format());
  std::memcpy(copy->data(), src.data(), src.totalBytes());
  return copy;
}

void PhWebCamTextureResource::prepareGpuResources() {
  if (_impl->uploadBuffer)
    uploadImageToGpu(*_impl->uploadBuffer);
}

void PhWebCamTextureResource::onEnable() {
  std::lock_guard lifecycleLock(_impl->lifecycleMutex);

  SDL_CameraID id = findCameraByName(_impl->deviceName);
  if (!id)
    return;

  SDL_CameraSpec requestedSpec{};
  bool specFound = false;

  int count = 0;
  SDL_CameraSpec **specs = SDL_GetCameraSupportedFormats(id, &count);
  if (specs) {
    for (int i = 0; i < count && !specFound; ++i) {
      if (!_impl->formatKey.empty()) {
        if (formatSpecToKey(*specs[i]) == _impl->formatKey) {
          requestedSpec = *specs[i];
          specFound = true;
        }
      } else if (isPreferredCameraFormat(specs[i]->format)) {
        requestedSpec = *specs[i];
        specFound = true;
      }
    }
    SDL_free(specs);
  }

  _impl->camera = SDL_OpenCamera(id, specFound ? &requestedSpec : nullptr);
  if (!_impl->camera) {
    PH_LOG_WARN("PhWebCamTextureResource: failed to open camera '{}': {}",
                _impl->deviceName, SDL_GetError());
    return;
  }

  SDL_CameraSpec actualSpec{};
  if (SDL_GetCameraFormat(_impl->camera, &actualSpec)) {
    PH_LOG_INFO("PhWebCamTextureResource: opened camera '{}' as {}",
                _impl->deviceName, formatSpecToKey(actualSpec));
  }

  _impl->capturing = true;
  _impl->running = true;
  _impl->captureThread =
      std::thread(&PhWebCamTextureResource::captureLoop, this);
}

void PhWebCamTextureResource::onDisable() {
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

void PhWebCamTextureResource::captureLoop() {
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

void PhWebCamTextureResource::update() {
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

  uploadImageToGpu(*_impl->uploadBuffer);
}

// ── Reflection
// ────────────────────────────────────────────────────────────────

PH_REGISTRATION {
  PhType<PhWebCamTextureResource>("PhWebCamTextureResource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .method("getDeviceListStr", &PhWebCamTextureResource::getDeviceListStr)
      .method("getFormatListStr", &PhWebCamTextureResource::getFormatListStr)
      .method("update", &PhWebCamTextureResource::update)
      .property("deviceName", &PhWebCamTextureResource::getDeviceName,
                &PhWebCamTextureResource::setDeviceName)
      .property_meta("options_method", "getDeviceListStr")
      .property("formatKey", &PhWebCamTextureResource::getFormatKey,
                &PhWebCamTextureResource::setFormatKey)
      .property_meta("options_method", "getFormatListStr")
      .readonly_property("isCapturing", &PhWebCamTextureResource::isCapturing)
      .readonly_property("hasPermission",
                         &PhWebCamTextureResource::hasPermission);
}
