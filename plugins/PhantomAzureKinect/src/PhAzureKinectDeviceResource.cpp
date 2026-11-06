#include "PhAzureKinectDeviceResource.hpp"
#include "PhAzureKinectConvert.hpp"
#include <PhDepthCamera.hpp>
#include <PhFilePath.hpp>
#include <PhImage.hpp>
#include <PhLog.hpp>
#include <PhReflection.hpp>
#include <PhThread.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <k4a/k4a.hpp>
#include <k4arecord/playback.hpp>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

namespace {

using namespace std::chrono_literals;
using Config = PhDepthCameraConfig;
using ImagePool = PhDepthCameraImagePool;
using Sensors = PhDepthCameraSensors;

// Infrared brightness that shows as white, as the SDK's viewer has it. The
// imager reports 16 bits and rarely gets near the top of them.
constexpr int kInfraredWhite = 1000;
// A gap in a recording longer than this is not waited out: it is skipped.
constexpr auto kLongestPlaybackWait = 500ms;

// Where the frames come from, beside what every depth camera is started with.
struct Source {
  PhAzureKinectInput input = PhAzureKinectInput::Camera;
  std::string recordingPath;
  bool recordingRepeat = true;
  PhAzureKinectSync syncMode = PhAzureKinectSync::Standalone;
  int subordinateDelay = 0;
  bool streamingLight = true;
};

// What a driver applies to a running camera, without restarting it.
struct Options {
  bool autoExposure = true;
  int exposureTime = 33330;
  PhAzureKinectPowerline powerline = PhAzureKinectPowerline::Hz60;
};

// ── The SDK's log ──────────────────────────────────────────────────────────
// Errors into the engine's log. While starting a camera they are kept instead,
// to go in the reason it did not start: that is said once, where the SDK would
// say it again with every retry.

thread_local std::string *t_sdkError = nullptr;

void logFromSdk(void *, k4a_log_level_t, const char *, int,
                const char *message) {
  std::string text = message ? message : "";
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
    text.pop_back();
  if (t_sdkError)
    *t_sdkError = std::move(text);
  else
    PH_LOG_WARN("azure kinect: {}", text);
}

std::mutex g_logMutex;
bool g_logRouted = false;

void routeSdkLog() {
  std::lock_guard<std::mutex> lock(g_logMutex);
  if (g_logRouted)
    return;
  // Each SDK library also logs to stdout unless told otherwise, read once
  // before it first logs. k4arecord has no callback to offer, so its errors go
  // no further than the reason a recording did not open.
  if (!std::getenv("K4A_ENABLE_LOG_TO_STDOUT"))
#ifdef _WIN32
    _putenv_s("K4A_ENABLE_LOG_TO_STDOUT", "0");
#else
    setenv("K4A_ENABLE_LOG_TO_STDOUT", "0", 0);
#endif
  g_logRouted = K4A_SUCCEEDED(
      k4a_set_debug_message_handler(logFromSdk, nullptr, K4A_LOG_LEVEL_ERROR));
}

void releaseSdkLog() {
  std::lock_guard<std::mutex> lock(g_logMutex);
  if (g_logRouted)
    k4a_set_debug_message_handler(nullptr, nullptr, K4A_LOG_LEVEL_OFF);
  g_logRouted = false;
}

class SdkErrorKeeper {
public:
  SdkErrorKeeper() : _previous(t_sdkError) { t_sdkError = &message; }
  ~SdkErrorKeeper() { t_sdkError = _previous; }
  SdkErrorKeeper(const SdkErrorKeeper &) = delete;
  SdkErrorKeeper &operator=(const SdkErrorKeeper &) = delete;

  std::string message;

private:
  std::string *_previous;
};

// ── The cameras connected ──────────────────────────────────────────────────
// A camera's serial number can only be read by opening it, which takes the SDK
// a moment and which only one can do at a time. So it is read once per camera,
// and again only when the number of cameras changes; one this module is
// streaming is not touched at all.

std::mutex g_devicesMutex;
std::vector<std::string> g_serials;         // by SDK index; empty is not known
std::map<uint32_t, std::string> g_streamed; // by SDK index

std::vector<std::string> connectedSerials() {
  std::lock_guard<std::mutex> lock(g_devicesMutex);
  const uint32_t count = k4a_device_get_installed_count();
  if (g_serials.size() != count)
    g_serials.assign(count, {});
  for (uint32_t i = 0; i < count; ++i) {
    if (const auto streamed = g_streamed.find(i); streamed != g_streamed.end())
      g_serials[i] = streamed->second;
    if (!g_serials[i].empty())
      continue;
    SdkErrorKeeper quiet; // held by another program: it just is not listed
    k4a_device_t handle = nullptr;
    if (K4A_SUCCEEDED(k4a_device_open(i, &handle)))
      g_serials[i] = k4a::device(handle).get_serialnum();
  }
  std::vector<std::string> serials = g_serials;
  std::erase(serials, std::string());
  return serials;
}

// The camera a serial names, or the first nobody here is streaming when it
// names none: opened, claimed and in g_streamed. Empty with the reason in `why`
// otherwise.
k4a::device takeCamera(const std::string &wanted, std::string &serial,
                       uint32_t &index, std::string &why) {
  std::lock_guard<std::mutex> lock(g_devicesMutex);
  const uint32_t count = k4a_device_get_installed_count();
  if (g_serials.size() != count)
    g_serials.assign(count, {});
  const auto isIt = [&](const std::string &found) {
    return wanted.empty() ? !phDepthCameraIsClaimed(found) : found == wanted;
  };

  SdkErrorKeeper refused;
  bool held = false;
  for (uint32_t i = 0; i < count; ++i) {
    if (const auto streamed = g_streamed.find(i);
        streamed != g_streamed.end()) {
      held |= streamed->second == wanted;
      continue;
    }
    if (!g_serials[i].empty() && !isIt(g_serials[i]))
      continue;
    k4a_device_t handle = nullptr;
    if (K4A_FAILED(k4a_device_open(i, &handle)))
      continue;
    k4a::device device(handle);
    g_serials[i] = device.get_serialnum();
    if (!isIt(g_serials[i]))
      continue;
    if (!phDepthCameraClaim(g_serials[i])) {
      why = g_serials[i] + " is already driven by another asset";
      return {};
    }
    serial = g_serials[i];
    index = i;
    g_streamed[i] = serial;
    return device;
  }

  if (held)
    why = wanted + " is already driven by another asset";
  else if (!refused.message.empty())
    why = "the camera would not open, and another program may have it (" +
          refused.message + ")";
  else if (count == 0 || !wanted.empty())
    why = wanted.empty() ? "no camera connected" : wanted + " is not connected";
  else
    why = "every camera connected is already driven by another asset";
  return {};
}

void giveCameraBack(uint32_t index, const std::string &serial) {
  std::lock_guard<std::mutex> lock(g_devicesMutex);
  g_streamed.erase(index);
  phDepthCameraRelease(serial);
}

// ── Pictures ───────────────────────────────────────────────────────────────

PhSensorStamp stampOf(const k4a::image &image) {
  PhSensorStamp stamp;
  stamp.deviceTimeNs =
      std::chrono::nanoseconds(image.get_device_timestamp()).count();
  return stamp;
}

std::shared_ptr<PhImage> rgbImage(const k4a::image &bgra, ImagePool &pool) {
  const int w = bgra.get_width_pixels();
  const int h = bgra.get_height_pixels();
  const int stride = bgra.get_stride_bytes();
  auto image = pool.acquire(w, h, PhPixelFormat::RGB8);
  const size_t rowBytes = phImageRowBytes(w, PhPixelFormat::RGB8);
  const uint8_t *from = bgra.get_buffer();
  for (int y = 0; y < h; ++y) {
    const uint8_t *src = from + static_cast<size_t>(y) * stride;
    uint8_t *dst = image->data() + y * rowBytes;
    for (int x = 0; x < w; ++x, src += 4, dst += 3) {
      dst[0] = src[2];
      dst[1] = src[1];
      dst[2] = src[0];
    }
  }
  return image;
}

std::shared_ptr<PhImage> depthImage(const k4a::image &depth, ImagePool &pool) {
  const int w = depth.get_width_pixels();
  const int h = depth.get_height_pixels();
  const int stride = depth.get_stride_bytes();
  auto image = pool.acquire(w, h, PhPixelFormat::R32F);
  auto *dst = reinterpret_cast<float *>(image->data());
  const uint8_t *from = depth.get_buffer();
  for (int y = 0; y < h; ++y) {
    const auto *row = reinterpret_cast<const uint16_t *>(
        from + static_cast<size_t>(y) * stride);
    for (int x = 0; x < w; ++x)
      dst[y * w + x] = static_cast<float>(row[x]) * 0.001f;
  }
  return image;
}

std::shared_ptr<PhImage> infraredImage(const k4a::image &infrared,
                                       ImagePool &pool) {
  const int w = infrared.get_width_pixels();
  const int h = infrared.get_height_pixels();
  const int stride = infrared.get_stride_bytes();
  auto image = pool.acquire(w, h, PhPixelFormat::R8);
  const size_t rowBytes = phImageRowBytes(w, PhPixelFormat::R8);
  const uint8_t *from = infrared.get_buffer();
  for (int y = 0; y < h; ++y) {
    const auto *row = reinterpret_cast<const uint16_t *>(
        from + static_cast<size_t>(y) * stride);
    uint8_t *dst = image->data() + y * rowBytes;
    for (int x = 0; x < w; ++x)
      dst[x] =
          static_cast<uint8_t>(std::min(row[x] * 255 / kInfraredWhite, 255));
  }
  return image;
}

// ── The camera ─────────────────────────────────────────────────────────────

// A running camera or recording: its handle, its claim, and the turn from what
// it hands over to what the sensors publish. Made and destroyed on the driver
// thread.
class Session : public PhDepthCamera {
public:
  // Null when it cannot start; `why` then says so, for the caller to log once
  // rather than once per retry.
  static std::unique_ptr<Session> start(const Config &config,
                                        const Source &source,
                                        const Sensors &sensors,
                                        std::string &why) {
    auto session = std::unique_ptr<Session>(new Session(sensors));
    SdkErrorKeeper sdk;
    try {
      const bool opened = source.input == PhAzureKinectInput::Recording
                              ? session->openRecording(config, source, why)
                              : session->openCamera(config, source, why);
      if (!opened)
        return nullptr;
    } catch (const k4a::error &e) {
      why = (session->_serial.empty() ? std::string("the camera")
                                      : session->_serial) +
            " failed to start: " + e.what();
      if (!sdk.message.empty())
        why += " (" + sdk.message + ")";
      return nullptr;
    }
    return session;
  }

  ~Session() override {
    if (_imuThread.joinable()) {
      _imuThread.request_stop();
      _imuThread.join();
    }
    if (_imuStarted)
      _device.stop_imu();
    if (_camerasStarted)
      _device.stop_cameras();
    _device.close();
    if (_claimed)
      giveCameraBack(_index, _serial);
  }

  const std::string &serial() const override { return _serial; }
  const std::string &name() const override { return _name; }
  bool ended() const override { return _ended; }

  PhDepthCameraInfo modes() const override {
    PhDepthCameraInfo info;
    info.depthModes = PhAzureKinect::depthModes();
    info.infraredModes = info.depthModes;
    info.colorModes = PhAzureKinect::colorModes();
    return info;
  }

  // One capture, published. False when none arrived in `timeout`.
  bool pump(std::chrono::milliseconds timeout) override {
    return _playback ? pumpRecording() : pumpCamera(timeout);
  }

  void apply(const Options &options) {
    if (!_device)
      return; // a recording's picture is what it is
    try {
      // 1 is 50 Hz, 2 is 60 Hz.
      _device.set_color_control(
          K4A_COLOR_CONTROL_POWERLINE_FREQUENCY, K4A_COLOR_CONTROL_MODE_MANUAL,
          options.powerline == PhAzureKinectPowerline::Hz50 ? 1 : 2);
      _device.set_color_control(K4A_COLOR_CONTROL_EXPOSURE_TIME_ABSOLUTE,
                                options.autoExposure
                                    ? K4A_COLOR_CONTROL_MODE_AUTO
                                    : K4A_COLOR_CONTROL_MODE_MANUAL,
                                options.exposureTime);
    } catch (const k4a::error &e) {
      PH_LOG_WARN("azure kinect: {} could not apply settings: {}", _serial,
                  e.what());
    }
  }

private:
  explicit Session(const Sensors &sensors) : _sensors(sensors) {}

  bool openCamera(const Config &config, const Source &source,
                  std::string &why) {
    const bool wantDepth = _sensors.depth || _sensors.infrared1;
    const bool wantColor = _sensors.color != nullptr;
    if (!wantDepth && !wantColor && !_sensors.imu) {
      why = "none of its streams is switched on";
      return false;
    }
    routeSdkLog();
    _device = takeCamera(config.serial, _serial, _index, why);
    if (!_device)
      return false;
    _claimed = true;
    _name = "Azure Kinect DK";

    const PhAzureKinect::StreamChoice choice = PhAzureKinect::chooseStreams(
        wantDepth, config.depthMode, wantColor, config.colorMode);
    if (choice.fellBack)
      PH_LOG_WARN("azure kinect: {} cannot run the requested modes as they are "
                  "-- both streams share one frame rate",
                  _serial);

    // BGRA is the one format the SDK both decodes to and can register.
    k4a_device_configuration_t start = K4A_DEVICE_CONFIG_INIT_DISABLE_ALL;
    start.color_format = K4A_IMAGE_FORMAT_COLOR_BGRA32;
    start.color_resolution = choice.color;
    start.depth_mode = choice.depth;
    start.camera_fps = choice.fps;
    // A capture with both or none: a registered picture needs its depth.
    start.synchronized_images_only = choice.depth != K4A_DEPTH_MODE_OFF &&
                                     choice.color != K4A_COLOR_RESOLUTION_OFF;
    start.disable_streaming_indicator = !source.streamingLight;
    switch (source.syncMode) {
    case PhAzureKinectSync::Master:
      start.wired_sync_mode = K4A_WIRED_SYNC_MODE_MASTER;
      break;
    case PhAzureKinectSync::Subordinate:
      start.wired_sync_mode = K4A_WIRED_SYNC_MODE_SUBORDINATE;
      // Only a subordinate may have one: the SDK refuses it from the others.
      start.subordinate_delay_off_master_usec =
          static_cast<uint32_t>(source.subordinateDelay);
      _awaitsMaster = true;
      break;
    default:
      start.wired_sync_mode = K4A_WIRED_SYNC_MODE_STANDALONE;
      break;
    }

    _calibration = _device.get_calibration(choice.depth, choice.color);
    _device.start_cameras(&start);
    _camerasStarted = true;

    if (_sensors.imu) {
      _device.start_imu();
      _imuStarted = true;
      _imuThread = std::jthread([this](std::stop_token stop) { runImu(stop); });
    }
    prepare(config, choice.depth, choice.color);
    return true;
  }

  bool openRecording(const Config &config, const Source &source,
                     std::string &why) {
    if (source.recordingPath.empty()) {
      why = "no recording chosen";
      return false;
    }
    const std::filesystem::path file =
        PhFilePath::resolve(source.recordingPath);
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error)) {
      why = source.recordingPath + " does not exist";
      return false;
    }
    routeSdkLog();
    _serial = source.recordingPath;
    _name = "Azure Kinect recording";
    // The SDK opens it with a narrow-character stream, which on Windows takes
    // the system's code page rather than UTF-8.
    _playback = k4a::playback::open(file.string().c_str());
    if (_playback.get_recording_length().count() <= 0) {
      why = source.recordingPath + " is empty";
      return false;
    }
    const k4a_record_configuration_t recorded =
        _playback.get_record_configuration();
    if (recorded.color_track_enabled)
      _playback.set_color_conversion(K4A_IMAGE_FORMAT_COLOR_BGRA32);
    _recordedImu = recorded.imu_track_enabled;
    _calibration = _playback.get_calibration();
    prepare(config,
            recorded.depth_track_enabled || recorded.ir_track_enabled
                ? recorded.depth_mode
                : K4A_DEPTH_MODE_OFF,
            recorded.color_track_enabled ? recorded.color_resolution
                                         : K4A_COLOR_RESOLUTION_OFF);
    return true;
  }

  // What follows from the streams that are running, whichever source runs them.
  void prepare(const Config &config, k4a_depth_mode_t depth,
               k4a_color_resolution_t color) {
    _range = PhAzureKinect::depthRange(depth);
    _depthIntrinsics =
        PhAzureKinect::intrinsicsOf(_calibration.depth_camera_calibration);
    _colorIntrinsics =
        PhAzureKinect::intrinsicsOf(_calibration.color_camera_calibration);

    const bool colorAndDepth = _sensors.depth && _sensors.color &&
                               depth != K4A_DEPTH_MODE_OFF &&
                               color != K4A_COLOR_RESOLUTION_OFF;
    _alignToColor = colorAndDepth && config.alignDepthToColor;
    _registerColor = colorAndDepth && !_alignToColor && config.registerColor;
    if (_alignToColor || _registerColor)
      _transformation = k4a::transformation(_calibration);
    placeSensors();
  }

  // Each sensor's pose in the depth imager's frame, from the camera's own
  // calibration, which has them whichever streams are on.
  void placeSensors() {
    const auto toDepth = [&](k4a_calibration_type_t from) {
      return PhAzureKinect::toMatrix(
          _calibration.extrinsics[from][K4A_CALIBRATION_TYPE_DEPTH]);
    };
    if (_sensors.color)
      _sensors.color->setToDevice(toDepth(K4A_CALIBRATION_TYPE_COLOR));
    if (_sensors.infrared1)
      _sensors.infrared1->setToDevice(PhMatrix4f::Identity());
    if (_sensors.imu)
      _sensors.imu->setToDevice(toDepth(K4A_CALIBRATION_TYPE_GYRO));
    if (_sensors.depth)
      // Depth aligned to colour sits on the colour grid, so in its frame.
      _sensors.depth->setToDevice(_alignToColor
                                      ? toDepth(K4A_CALIBRATION_TYPE_COLOR)
                                      : PhMatrix4f::Identity());
  }

  bool pumpCamera(std::chrono::milliseconds timeout) {
    k4a::capture capture;
    try {
      if (!_device.get_capture(&capture, timeout))
        // A subordinate has nothing to do until its master starts, which may be
        // a while: that is not the silence of a camera that has gone.
        return _awaitsMaster;
    } catch (const k4a::error &e) {
      // Unplugged, usually. The SDK says so at once and every time asked, so
      // once here, and at the usual pace until the driver starts it over.
      if (!_failed)
        PH_LOG_WARN("azure kinect: {} stopped: {}", _serial, e.what());
      _failed = true;
      _awaitsMaster = false;
      std::this_thread::sleep_for(timeout);
      return false;
    }
    _awaitsMaster = false;
    publish(capture);
    return true;
  }

  bool pumpRecording() {
    k4a::capture capture;
    if (!_playback.get_next_capture(&capture)) {
      _ended = true;
      return false;
    }
    const std::optional<std::chrono::microseconds> time = timeOf(capture);
    if (time) {
      waitForItsTime(*time);
      publishRecordedImu(*time);
    }
    publish(capture);
    return true;
  }

  static std::optional<std::chrono::microseconds>
  timeOf(const k4a::capture &capture) {
    for (const k4a::image &image :
         {capture.get_depth_image(), capture.get_ir_image(),
          capture.get_color_image()})
      if (image)
        return image.get_device_timestamp();
    return std::nullopt;
  }

  // The SDK reads a recording as fast as it is asked, so the pace is kept here.
  void waitForItsTime(std::chrono::microseconds time) {
    const auto now = std::chrono::steady_clock::now();
    const auto due = _playbackStart + (time - _playbackBase);
    if (!_playing || due - now > kLongestPlaybackWait || due < now - 1s) {
      _playing = true;
      _playbackStart = now;
      _playbackBase = time;
      return;
    }
    std::this_thread::sleep_until(due);
  }

  void publishRecordedImu(std::chrono::microseconds until) {
    if (!_sensors.imu || !_recordedImu)
      return;
    for (;;) {
      if (!_pendingImu) {
        k4a_imu_sample_t sample;
        if (!_playback.get_next_imu_sample(&sample)) {
          _recordedImu = false;
          return;
        }
        _pendingImu = sample;
      }
      if (std::chrono::microseconds(_pendingImu->acc_timestamp_usec) > until)
        return;
      publishImu(*_pendingImu);
      _pendingImu.reset();
    }
  }

  // The SDK's samples come in bursts, faster than frames, and it drops what is
  // not taken: on their own thread.
  void runImu(std::stop_token stop) {
    PhThread::setCurrentThreadName("Azure Kinect IMU");
    while (!stop.stop_requested()) {
      try {
        k4a_imu_sample_t sample;
        if (_device.get_imu_sample(&sample, 100ms))
          publishImu(sample);
      } catch (const k4a::error &) {
        return; // the capture loop has the same news, and says so
      }
    }
  }

  void publishImu(const k4a_imu_sample_t &sample) {
    PhImuFrame frame;
    frame.stamp.deviceTimeNs =
        static_cast<int64_t>(sample.acc_timestamp_usec) * 1000;
    // m/s^2 and rad/s, both in every sample.
    frame.accel = PhVector3f(sample.acc_sample.xyz.x, sample.acc_sample.xyz.y,
                             sample.acc_sample.xyz.z);
    frame.gyro = PhVector3f(sample.gyro_sample.xyz.x, sample.gyro_sample.xyz.y,
                            sample.gyro_sample.xyz.z);
    frame.hasAccel = true;
    frame.hasGyro = true;
    _sensors.imu->publish(std::move(frame));
  }

  void publish(const k4a::capture &capture) {
    const k4a::image color = capture.get_color_image();
    std::shared_ptr<const PhImage> colorImage;
    if (_sensors.color && color &&
        color.get_format() == K4A_IMAGE_FORMAT_COLOR_BGRA32) {
      colorImage = rgbImage(color, _colorPool);
      PhCameraFrame frame;
      frame.stamp = stampOf(color);
      frame.image = colorImage;
      frame.intrinsics = _colorIntrinsics;
      _sensors.color->publish(std::move(frame));
    }

    if (_sensors.infrared1)
      if (const k4a::image infrared = capture.get_ir_image()) {
        PhCameraFrame frame;
        frame.stamp = stampOf(infrared);
        frame.image = infraredImage(infrared, _infraredPool);
        frame.intrinsics = _depthIntrinsics;
        _sensors.infrared1->publish(std::move(frame));
      }

    const k4a::image depth = capture.get_depth_image();
    if (!_sensors.depth || !depth)
      return;
    PhDepthFrame frame;
    frame.stamp = stampOf(depth);
    frame.minRange = _range.min;
    frame.maxRange = _range.max;
    frame.intrinsics = _depthIntrinsics;

    // The GPU's work, and it can fail where the camera does not: on a machine
    // without OpenGL a recording still plays. Then it goes without, and says so
    // once.
    try {
      if (_alignToColor) {
        if (!colorImage)
          return; // on the colour grid, of a colour picture it does not have
        if (!_alignedDepth)
          _alignedDepth = k4a::image::create(
              K4A_IMAGE_FORMAT_DEPTH16, color.get_width_pixels(),
              color.get_height_pixels(),
              color.get_width_pixels() * static_cast<int>(sizeof(uint16_t)));
        _transformation.depth_image_to_color_camera(depth, &_alignedDepth);
        frame.depth = depthImage(_alignedDepth, _depthPool);
        frame.intrinsics = _colorIntrinsics;
        frame.color = colorImage; // depth is on the colour grid now
      } else if (_registerColor && colorImage) {
        if (!_registeredColor)
          _registeredColor = k4a::image::create(
              K4A_IMAGE_FORMAT_COLOR_BGRA32, depth.get_width_pixels(),
              depth.get_height_pixels(), depth.get_width_pixels() * 4);
        _transformation.color_image_to_depth_camera(depth, color,
                                                    &_registeredColor);
        frame.color = rgbImage(_registeredColor, _registeredPool);
      }
    } catch (const k4a::error &e) {
      PH_LOG_WARN("azure kinect: {} cannot register depth and colour: {}",
                  _serial, e.what());
      _alignToColor = false;
      _registerColor = false;
      placeSensors();
    }
    if (!frame.depth) {
      frame.depth = depthImage(depth, _depthPool);
      frame.intrinsics = _depthIntrinsics;
    }
    _sensors.depth->publish(std::move(frame));
  }

  Sensors _sensors;
  std::string _serial;
  std::string _name;
  bool _claimed = false;
  uint32_t _index = 0;

  k4a::device _device;
  bool _camerasStarted = false;
  bool _imuStarted = false;
  bool _awaitsMaster = false;
  bool _failed = false;
  std::jthread _imuThread;

  k4a::playback _playback;
  bool _ended = false;
  bool _recordedImu = false;
  std::optional<k4a_imu_sample_t> _pendingImu;
  bool _playing = false;
  std::chrono::steady_clock::time_point _playbackStart;
  std::chrono::microseconds _playbackBase{0};

  k4a::calibration _calibration;
  k4a::transformation _transformation;
  bool _alignToColor = false;
  bool _registerColor = false;
  k4a::image _alignedDepth;
  k4a::image _registeredColor;
  PhCameraIntrinsics _depthIntrinsics;
  PhCameraIntrinsics _colorIntrinsics;
  PhAzureKinect::DepthRange _range;

  ImagePool _colorPool;
  ImagePool _infraredPool;
  ImagePool _depthPool;
  ImagePool _registeredPool;
};

} // namespace

struct PhAzureKinectDeviceResource::Impl {
  mutable std::mutex mutex;
  Source source;
  Options options;

  // A setting that restarts the camera, when it is a change.
  template <typename T> bool assign(T Source::*field, T value) {
    std::lock_guard<std::mutex> lock(mutex);
    if (source.*field == value)
      return false;
    source.*field = std::move(value);
    return true;
  }
  // One that applies to the running camera, when it is a change.
  template <typename T> bool assign(T Options::*field, T value) {
    std::lock_guard<std::mutex> lock(mutex);
    if (options.*field == value)
      return false;
    options.*field = std::move(value);
    return true;
  }
  template <typename Holder, typename T>
  T get(const Holder &holder, T Holder::*field) const {
    std::lock_guard<std::mutex> lock(mutex);
    return holder.*field;
  }
};

PhAzureKinectDeviceResource::PhAzureKinectDeviceResource()
    : _impl(std::make_unique<Impl>()) {}

PhAzureKinectDeviceResource::~PhAzureKinectDeviceResource() { stopCamera(); }

void PhAzureKinectDeviceResource::stopAll() {
  PhDepthCameraResource::stopAll([](PhDepthCameraResource &camera) {
    return dynamic_cast<PhAzureKinectDeviceResource *>(&camera) != nullptr;
  });
  releaseSdkLog();
}

std::vector<PhDepthCameraInfo>
PhAzureKinectDeviceResource::listCameras() const {
  routeSdkLog();
  std::vector<PhDepthCameraInfo> cameras;
  for (std::string &serial : connectedSerials()) {
    PhDepthCameraInfo camera;
    camera.serial = std::move(serial);
    camera.name = "Azure Kinect DK";
    camera.depthModes = PhAzureKinect::depthModes();
    camera.infraredModes = camera.depthModes;
    camera.colorModes = PhAzureKinect::colorModes();
    cameras.push_back(std::move(camera));
  }
  return cameras;
}

std::unique_ptr<PhDepthCamera>
PhAzureKinectDeviceResource::openCamera(const PhDepthCameraConfig &config,
                                        const PhDepthCameraSensors &sensors,
                                        std::string &why) {
  Source source;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    source = _impl->source;
  }
  return Session::start(config, source, sensors, why);
}

void PhAzureKinectDeviceResource::applyLiveSettings(PhDepthCamera &camera) {
  Options options;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    options = _impl->options;
  }
  static_cast<Session &>(camera).apply(options);
}

bool PhAzureKinectDeviceResource::repeatsWhenEnded() const {
  return _impl->get(_impl->source, &Source::recordingRepeat);
}

PhAzureKinectInput PhAzureKinectDeviceResource::getInput() const {
  return _impl->get(_impl->source, &Source::input);
}
void PhAzureKinectDeviceResource::setInput(PhAzureKinectInput input) {
  if (_impl->assign(&Source::input, input)) {
    restartCamera();
    notifyPropertyChanged("input");
  }
}

std::string PhAzureKinectDeviceResource::getRecordingPath() const {
  return _impl->get(_impl->source, &Source::recordingPath);
}
void PhAzureKinectDeviceResource::setRecordingPath(const std::string &path) {
  if (_impl->assign(&Source::recordingPath, path)) {
    restartCamera();
    notifyPropertyChanged("recordingPath");
  }
}

bool PhAzureKinectDeviceResource::getRecordingRepeat() const {
  return _impl->get(_impl->source, &Source::recordingRepeat);
}
void PhAzureKinectDeviceResource::setRecordingRepeat(bool repeat) {
  if (_impl->assign(&Source::recordingRepeat, repeat)) {
    restartCamera();
    notifyPropertyChanged("recordingRepeat");
  }
}

PhAzureKinectSync PhAzureKinectDeviceResource::getSyncMode() const {
  return _impl->get(_impl->source, &Source::syncMode);
}
void PhAzureKinectDeviceResource::setSyncMode(PhAzureKinectSync mode) {
  if (_impl->assign(&Source::syncMode, mode)) {
    restartCamera();
    notifyPropertyChanged("syncMode");
  }
}

int PhAzureKinectDeviceResource::getSubordinateDelay() const {
  return _impl->get(_impl->source, &Source::subordinateDelay);
}
void PhAzureKinectDeviceResource::setSubordinateDelay(int microseconds) {
  if (_impl->assign(&Source::subordinateDelay, std::max(0, microseconds))) {
    restartCamera();
    notifyPropertyChanged("subordinateDelay");
  }
}

bool PhAzureKinectDeviceResource::getStreamingLight() const {
  return _impl->get(_impl->source, &Source::streamingLight);
}
void PhAzureKinectDeviceResource::setStreamingLight(bool on) {
  if (_impl->assign(&Source::streamingLight, on)) {
    restartCamera();
    notifyPropertyChanged("streamingLight");
  }
}

bool PhAzureKinectDeviceResource::getAutoExposure() const {
  return _impl->get(_impl->options, &Options::autoExposure);
}
void PhAzureKinectDeviceResource::setAutoExposure(bool automatic) {
  if (_impl->assign(&Options::autoExposure, automatic)) {
    liveSettingsChanged();
    notifyPropertyChanged("autoExposure");
  }
}

int PhAzureKinectDeviceResource::getExposureTime() const {
  return _impl->get(_impl->options, &Options::exposureTime);
}
void PhAzureKinectDeviceResource::setExposureTime(int microseconds) {
  if (_impl->assign(&Options::exposureTime, std::max(0, microseconds))) {
    liveSettingsChanged();
    notifyPropertyChanged("exposureTime");
  }
}

PhAzureKinectPowerline PhAzureKinectDeviceResource::getPowerline() const {
  return _impl->get(_impl->options, &Options::powerline);
}
void PhAzureKinectDeviceResource::setPowerline(
    PhAzureKinectPowerline frequency) {
  if (_impl->assign(&Options::powerline, frequency)) {
    liveSettingsChanged();
    notifyPropertyChanged("powerline");
  }
}

PH_REGISTRATION {
  // Stored in assets by name, so new values are appended, never inserted.
  PhEnum<PhAzureKinectInput>("AzureKinectInput")
      .module("AzureKinect")
      .value("Camera", PhAzureKinectInput::Camera)
      .value("Recording", PhAzureKinectInput::Recording);
  PhEnum<PhAzureKinectSync>("AzureKinectSync")
      .module("AzureKinect")
      .value("Standalone", PhAzureKinectSync::Standalone)
      .value("Master", PhAzureKinectSync::Master)
      .value("Subordinate", PhAzureKinectSync::Subordinate);
  PhEnum<PhAzureKinectPowerline>("AzureKinectPowerline")
      .module("AzureKinect")
      .value("Hz50", PhAzureKinectPowerline::Hz50)
      .value("Hz60", PhAzureKinectPowerline::Hz60);

  constexpr int kCamera = static_cast<int>(PhAzureKinectInput::Camera);
  constexpr int kRecording = static_cast<int>(PhAzureKinectInput::Recording);
  constexpr int kSubordinate = static_cast<int>(PhAzureKinectSync::Subordinate);

  PhType<PhAzureKinectDeviceResource>("AzureKinectDeviceResource")
      .module("AzureKinect")
      .constructor<>()
      .base_class<PhDepthCameraResource>()
      .type_meta(PhMeta::Category, "Device")
      // A picture to preview live, and so a source for a Media Player.
      .type_meta(PhMeta::AssetPreview, "media")
      .property("input", &PhAzureKinectDeviceResource::getInput,
                &PhAzureKinectDeviceResource::setInput)
      .meta(PhMeta::Description,
            "A camera on USB, or an .mkv recorded from one.")
      .property(
          "recordingPath",
          [](const PhAzureKinectDeviceResource &r) {
            return r.getRecordingPath();
          },
          [](PhAzureKinectDeviceResource &r, const std::string &v) {
            r.setRecordingPath(v);
          })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Azure Kinect recording (*.mkv)")
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kRecording)
      .meta(PhMeta::Description,
            "A recording made with k4arecorder or the Azure Kinect Viewer.")
      .property("recordingRepeat",
                &PhAzureKinectDeviceResource::getRecordingRepeat,
                &PhAzureKinectDeviceResource::setRecordingRepeat)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kRecording)
      .meta(PhMeta::Description, "Play the recording again when it ends.")
      .property("syncMode", &PhAzureKinectDeviceResource::getSyncMode,
                &PhAzureKinectDeviceResource::setSyncMode)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCamera)
      .meta(PhMeta::Description,
            "This camera's part in a rig wired through its sync jacks. A "
            "subordinate waits for its master's signal.")
      .property("subordinateDelay",
                &PhAzureKinectDeviceResource::getSubordinateDelay,
                &PhAzureKinectDeviceResource::setSubordinateDelay)
      .meta(PhMeta::EditorVisibleWhen, "syncMode")
      .meta(PhMeta::EditorVisibleEquals, kSubordinate)
      .meta(PhMeta::Description,
            "Microseconds after the master, at least 160 apart between "
            "cameras so that one's laser does not reach another.")
      .property("streamingLight",
                &PhAzureKinectDeviceResource::getStreamingLight,
                &PhAzureKinectDeviceResource::setStreamingLight)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCamera)
      .meta(PhMeta::Description, "The white light on the front while it runs.")
      .property("autoExposure", &PhAzureKinectDeviceResource::getAutoExposure,
                &PhAzureKinectDeviceResource::setAutoExposure)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCamera)
      .property("exposureTime", &PhAzureKinectDeviceResource::getExposureTime,
                &PhAzureKinectDeviceResource::setExposureTime)
      .meta(PhMeta::EditorVisibleWhen, "autoExposure")
      .meta(PhMeta::EditorVisibleEquals, false)
      .meta(PhMeta::Description,
            "Colour exposure in microseconds. A rig keeps its colour in step "
            "only with this fixed, and the same on every camera.")
      .property("powerline", &PhAzureKinectDeviceResource::getPowerline,
                &PhAzureKinectDeviceResource::setPowerline)
      .meta(PhMeta::EditorVisibleWhen, "input")
      .meta(PhMeta::EditorVisibleEquals, kCamera)
      .meta(PhMeta::Description,
            "The local mains frequency, which keeps lights from flickering in "
            "the colour picture.");
}
