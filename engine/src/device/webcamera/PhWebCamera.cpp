#include "device/webcamera/PhWebCamera.hpp"

#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include <video/PhVideoFramePool.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <format>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include <SDL3/SDL_camera.h>
#include <libyuv/convert_argb.h>
#include <libyuv/convert_from_argb.h>

namespace {

std::string formatSpecToKey(const SDL_CameraSpec &spec) {
  int fps = spec.framerate_denominator > 0
                ? spec.framerate_numerator / spec.framerate_denominator
                : 0;
  return std::format("{}x{} {} {}fps", spec.width, spec.height,
                     SDL_GetPixelFormatName(spec.format), fps);
}

bool isPreferredCameraFormat(SDL_PixelFormat format) {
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

using Clock = std::chrono::steady_clock;

// How often a camera that is not there is looked for, how often an open one is
// checked for still being plugged in, and how long one may stay quiet.
constexpr auto kLookAgain = std::chrono::seconds(1);
constexpr auto kCheckListed = std::chrono::milliseconds(500);
constexpr auto kSilence = std::chrono::seconds(3);

// The camera of this name; with an empty name, the first. ⚠️ Never another
// one in its place: a robot's wrist camera quietly replaced by a laptop's is
// a picture of the wrong world.
SDL_CameraID findCameraByName(const std::string &name) {
  int count = 0;
  SDL_CameraID *cameras = SDL_GetCameras(&count);
  if (!cameras)
    return 0;

  // Of two by the name, the newest: ids only grow, and one unplugged may
  // still be listed for a while beside the same camera plugged back in.
  SDL_CameraID found = 0;
  for (int i = 0; i < count; ++i) {
    const char *camName = SDL_GetCameraName(cameras[i]);
    if (name.empty() ? !found : (camName && name == camName))
      found = std::max(found, cameras[i]);
  }
  SDL_free(cameras);
  return found;
}

// Whether SDL still lists the camera. One unplugged stays open as a zombie
// that hands out blank frames at its rate, so its frames do not tell.
bool isListed(SDL_CameraID id) {
  int count = 0;
  SDL_CameraID *cameras = SDL_GetCameras(&count);
  if (!cameras)
    return false;
  const bool listed =
      std::find(cameras, cameras + count, id) != cameras + count;
  SDL_free(cameras);
  return listed;
}

size_t surfaceDataSize(const SDL_Surface &surface) {
  if (surface.format == SDL_PIXELFORMAT_MJPG)
    return static_cast<size_t>(surface.pitch);
  return static_cast<size_t>(surface.pitch) * surface.h;
}

void convertYvyuToYuy2(const uint8_t *src, int srcPitch, uint8_t *dst,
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

void forceOpaqueAlpha(std::vector<uint8_t> &rgbaBuffer) {
  for (size_t i = 3; i < rgbaBuffer.size(); i += 4)
    rgbaBuffer[i] = 255;
}

bool convertFrameToRgba(const SDL_Surface &frame,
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

} // namespace

struct PhWebCamera::Impl {
  std::string deviceName;
  std::string formatKey;

  // Owned by the capture thread while it runs.
  SDL_Camera *camera{nullptr};
  SDL_CameraID cameraId{0};
  // Wanted open: the capture thread runs, opening the camera when it is there
  // and again after it was lost.
  std::atomic<bool> capturing{false};
  std::atomic<bool> connected{false};
  std::atomic<bool> missing{false};
  std::string why; // under listenerMutex; empty until first looked for
  std::atomic<bool> permissionGranted{false};

  std::jthread captureThread;

  // Held while listeners are called, so removing one waits for it.
  std::mutex listenerMutex;
  std::vector<std::pair<uint64_t, FrameListener>> listeners;
  std::vector<std::pair<uint64_t, StateListener>> stateListeners;
  uint64_t nextListener = 1;

  void setConnected(bool now, std::string reason) {
    std::lock_guard lock(listenerMutex);
    if (connected.load() == now && why == reason)
      return;
    connected = now;
    why = std::move(reason);
    for (const auto &[id, listener] : stateListeners)
      listener(now, why);
  }

  // Buffers are recycled: a camera produces one every 16ms for as long as it
  // is open.
  PhVideoFramePool pool;
  std::vector<uint8_t> rgbaBuffer;

  std::mutex lifecycleMutex;
};

PhWebCamera::PhWebCamera() : _impl(std::make_unique<Impl>()) {}

PhWebCamera::~PhWebCamera() { close(); }

void PhWebCamera::setDeviceName(const std::string &name) {
  const bool restart = isCapturing();
  if (restart)
    close();
  {
    std::lock_guard lifecycleLock(_impl->lifecycleMutex);
    _impl->deviceName = name;
  }
  if (restart)
    open();
}

std::string PhWebCamera::getDeviceName() const { return _impl->deviceName; }

void PhWebCamera::setFormatKey(const std::string &key) {
  const bool restart = isCapturing();
  if (restart)
    close();
  {
    std::lock_guard lifecycleLock(_impl->lifecycleMutex);
    _impl->formatKey = key;
  }
  if (restart)
    open();
}

std::string PhWebCamera::getFormatKey() const { return _impl->formatKey; }

std::string PhWebCamera::listDevices() {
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

std::string PhWebCamera::listFormats(const std::string &deviceName) {
  SDL_CameraID id = findCameraByName(deviceName);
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

bool PhWebCamera::open() {
  std::lock_guard lifecycleLock(_impl->lifecycleMutex);
  if (_impl->capturing.load())
    return true;
  _impl->capturing = true;
  _impl->captureThread =
      std::jthread([this](std::stop_token st) { captureLoop(st); });
  return true;
}

void PhWebCamera::close() {
  std::unique_lock lifecycleLock(_impl->lifecycleMutex);
  if (!_impl->capturing.load())
    return;

  if (_impl->captureThread.joinable()) {
    _impl->captureThread.request_stop();
    lifecycleLock.unlock();
    _impl->captureThread.join();
    lifecycleLock.lock();
  }

  _impl->capturing = false;
  _impl->permissionGranted = false;
  _impl->missing = false;
  _impl->setConnected(false, "");
}

bool PhWebCamera::openDevice() {
  std::string name, formatKey;
  {
    std::lock_guard lifecycleLock(_impl->lifecycleMutex);
    name = _impl->deviceName;
    formatKey = _impl->formatKey;
  }
  const SDL_CameraID id = findCameraByName(name);
  _impl->missing = !id;
  if (!id) {
    _impl->setConnected(false, name.empty() ? "no camera"
                                            : "'" + name +
                                                  "' is not "
                                                  "plugged in");
    return false;
  }

  SDL_CameraSpec requestedSpec{};
  bool specFound = false;
  int count = 0;
  SDL_CameraSpec **specs = SDL_GetCameraSupportedFormats(id, &count);
  if (specs) {
    for (int i = 0; i < count && !specFound; ++i) {
      if (!formatKey.empty()) {
        if (formatSpecToKey(*specs[i]) == formatKey) {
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
    _impl->setConnected(
        false, std::format("'{}' will not open: {}", name, SDL_GetError()));
    return false;
  }
  _impl->cameraId = id;
  SDL_CameraSpec actualSpec{};
  std::string format;
  if (SDL_GetCameraFormat(_impl->camera, &actualSpec))
    format = formatSpecToKey(actualSpec);
  PH_LOG_INFO("PhWebCamera: opened camera '{}' as {}", name, format);
  _impl->setConnected(true, format);
  return true;
}

void PhWebCamera::closeDevice(const std::string &why) {
  if (!_impl->camera)
    return;
  SDL_CloseCamera(_impl->camera);
  _impl->camera = nullptr;
  _impl->cameraId = 0;
  _impl->setConnected(false, why);
}

bool PhWebCamera::isCapturing() const { return _impl->capturing.load(); }

bool PhWebCamera::hasPermission() const {
  return _impl->permissionGranted.load();
}

bool PhWebCamera::isConnected() const { return _impl->connected.load(); }

bool PhWebCamera::isWaitingForMissing() const {
  return _impl->capturing.load() && !_impl->connected.load() &&
         _impl->missing.load();
}

uint64_t PhWebCamera::addStateListener(StateListener listener) {
  std::lock_guard lock(_impl->listenerMutex);
  const uint64_t id = _impl->nextListener++;
  listener(_impl->connected.load(), _impl->why);
  _impl->stateListeners.emplace_back(id, std::move(listener));
  return id;
}

void PhWebCamera::removeStateListener(uint64_t id) {
  std::lock_guard lock(_impl->listenerMutex);
  std::erase_if(_impl->stateListeners,
                [id](const auto &entry) { return entry.first == id; });
}

uint64_t PhWebCamera::addFrameListener(FrameListener listener) {
  std::lock_guard lock(_impl->listenerMutex);
  const uint64_t id = _impl->nextListener++;
  _impl->listeners.emplace_back(id, std::move(listener));
  return id;
}

void PhWebCamera::removeFrameListener(uint64_t id) {
  std::lock_guard lock(_impl->listenerMutex);
  std::erase_if(_impl->listeners,
                [id](const auto &entry) { return entry.first == id; });
}

void PhWebCamera::captureLoop(std::stop_token stopToken) {
  // Lost -- unplugged, or gone quiet -- it is let go and looked for again, so
  // one plugged back in carries on by itself.
  Clock::time_point lookedFor{}, checked{}, heard{};
  std::string missing;
  while (!stopToken.stop_requested()) {
    const auto now = Clock::now();
    if (!_impl->camera) {
      if (now - lookedFor < kLookAgain) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        continue;
      }
      lookedFor = now;
      if (!openDevice()) {
        std::lock_guard lock(_impl->listenerMutex);
        if (missing != _impl->why)
          PH_LOG_WARN("PhWebCamera: {} -- looking again", _impl->why);
        missing = _impl->why;
        continue;
      }
      missing.clear();
      checked = heard = now;
    }
    if (now - checked >= kCheckListed) {
      checked = now;
      if (!isListed(_impl->cameraId)) {
        PH_LOG_WARN("PhWebCamera: '{}' was unplugged", getDeviceName());
        closeDevice("unplugged");
        continue;
      }
    }

    SDL_Camera *camera = _impl->camera;
    const auto permission = SDL_GetCameraPermissionState(camera);
    if (permission == SDL_CAMERA_PERMISSION_STATE_DENIED) {
      closeDevice("the OS refused the camera");
      break;
    }
    // ⚠️ Waiting on the person to allow it (macOS) is not silence: reopening
    // would ask them again.
    if (permission == SDL_CAMERA_PERMISSION_STATE_PENDING)
      heard = now;
    if (now - heard > kSilence) {
      PH_LOG_WARN("PhWebCamera: '{}' stopped sending pictures",
                  getDeviceName());
      closeDevice("no pictures");
      continue;
    }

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

    std::shared_ptr<PhImage> image =
        _impl->pool.acquireImage(w, h, PhPixelFormat::RGBA8);
    if (!image)
      continue;
    // Filling it before handing it on is the one moment it is not shared.
    std::memcpy(image->data(), _impl->rgbaBuffer.data(),
                _impl->rgbaBuffer.size());

    // Heard only once a picture went out: an unplugged camera's stand-in
    // frames do not convert, and must not keep it counted as there.
    heard = now;
    std::lock_guard lock(_impl->listenerMutex);
    for (const auto &[id, listener] : _impl->listeners)
      listener(image, timestampNS);
  }
  closeDevice("");
}
