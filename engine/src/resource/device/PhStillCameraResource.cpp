#include "resource/device/PhStillCameraResource.hpp"

#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

namespace {

using Clock = std::chrono::steady_clock;

// How long a camera that would not open waits before it is tried again.
// How long a loop with no live view sleeps between looks at the camera's
// events.
constexpr auto kIdlePoll = std::chrono::milliseconds(50);
// How long a live view that is not ready waits before asking again.
constexpr auto kNotReadyWait = std::chrono::milliseconds(10);
// Reading the body's settings takes a tenth of a second over USB, during which
// live view stops: however fast the dial turns, at most this often.
constexpr auto kControlRefreshInterval = std::chrono::seconds(1);
// The dropdown asks on every panel refresh; listing walks the USB bus.
constexpr auto kListCacheTime = std::chrono::seconds(2);
// Frames in a row that may fail before live view is turned off and on again.
constexpr int kLiveViewFailures = 5;
// How long a live view the body refused waits. A body without one is asked this
// often for nothing, and one in its menus comes back by itself.
constexpr auto kLiveViewRetryInterval = std::chrono::seconds(5);

// One camera, one asset: the ids being driven in this process. Two assets would
// fight over one USB interface, and the loser's message would blame the OS.
std::mutex g_claimsMutex;
std::set<std::string> g_claims;

bool claim(const std::string &id) {
  std::lock_guard<std::mutex> lock(g_claimsMutex);
  return g_claims.insert(id).second;
}

void unclaim(const std::string &id) {
  std::lock_guard<std::mutex> lock(g_claimsMutex);
  g_claims.erase(id);
}

bool isClaimed(const std::string &id) {
  std::lock_guard<std::mutex> lock(g_claimsMutex);
  return g_claims.contains(id);
}

// Which camera an asset's id means now. The id first; failing that a camera of
// the same model when there is exactly one, since the id of a body that gives
// no serial number is the USB port it was on.
const PhStillCameraInfo *
resolveCamera(const std::vector<PhStillCameraInfo> &cameras,
              const std::string &wanted) {
  if (wanted.empty()) {
    for (const auto &camera : cameras)
      if (!isClaimed(camera.id))
        return &camera;
    return nullptr;
  }
  for (const auto &camera : cameras)
    if (camera.id == wanted)
      return &camera;
  const PhStillCameraInfo *sameModel = nullptr;
  for (const auto &camera : cameras) {
    if (!wanted.starts_with(camera.name))
      continue;
    if (sameModel)
      return nullptr; // two of them: which one is not ours to guess
    sameModel = &camera;
  }
  return sameModel;
}

std::shared_ptr<const PhImage> decodeJpeg(const std::vector<uint8_t> &bytes) {
  auto image = std::make_shared<PhImage>();
  if (bytes.empty() || !image->load(bytes.data(), bytes.size()))
    return nullptr;
  return image;
}

// Files keep the camera's name, which only counts to 9999 and is the same on
// every body, behind the moment they were taken.
std::filesystem::path uniquePath(const std::filesystem::path &directory,
                                 const std::string &fileName) {
  const auto now = std::chrono::system_clock::now();
  const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
  std::tm local{};
#ifdef _WIN32
  localtime_s(&local, &seconds);
#else
  localtime_r(&seconds, &local);
#endif
  char stamp[32];
  std::strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S_", &local);

  const std::filesystem::path name = std::filesystem::path(fileName).filename();
  const std::string stem = stamp + name.stem().string();
  const std::string extension = name.extension().string();
  std::filesystem::path path = directory / (stem + extension);
  for (int n = 1; std::filesystem::exists(path); ++n)
    path = directory / std::format("{}-{}{}", stem, n, extension);
  return path;
}

bool writeFile(const std::filesystem::path &path,
               const std::vector<uint8_t> &data) {
  std::ofstream file(path, std::ios::binary);
  file.write(reinterpret_cast<const char *>(data.data()),
             static_cast<std::streamsize>(data.size()));
  return file.good();
}

} // namespace

struct PhStillCameraResource::Impl {
  struct Request {
    std::function<void(PhStillCamera &)> fn;
    bool done = false;
    bool ran = false;
  };

  class Access : public PhStillCameraAccess {
  public:
    explicit Access(std::weak_ptr<Impl> impl)
        : PhStillCameraAccess("Still"), _impl(std::move(impl)) {}

    PhStillCaptureResult capture() override {
      auto impl = _impl.lock();
      if (!impl)
        return {false, "The camera is gone"};
      return impl->takePicture();
    }

    bool autofocus(std::string &error) override {
      auto impl = _impl.lock();
      if (!impl) {
        error = "The camera is gone";
        return false;
      }
      bool ok = false;
      if (!impl->run(
              [&](PhStillCamera &camera) { ok = camera.autofocus(error); })) {
        error = impl->owner->getStatus().message;
        return false;
      }
      return ok;
    }

  private:
    std::weak_ptr<Impl> _impl;
  };

  PhStillCameraResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> liveView =
      std::make_shared<PhCameraSensor>("Live View");
  std::shared_ptr<PhCameraSensor> photo =
      std::make_shared<PhCameraSensor>("Photo");

  mutable std::mutex mutex;
  std::condition_variable_any wake; // a request or a change was asked for
  std::condition_variable finished; // a request completed or was abandoned
  std::vector<std::shared_ptr<Request>> requests;
  bool open = false;

  // Settings, read by the thread under the mutex.
  std::string camera;
  bool wantLiveView = true;
  std::string saveDirectory = "project://captures";
  bool keepOnCamera = false;
  std::map<std::string, std::string> authored; // control name -> value
  std::set<std::string> pendingControls;       // changed, not yet sent
  std::map<std::string, std::string>
      refused; // the value last logged as refused

  // What the thread found out.
  std::vector<PhStillCameraControl> controls;

  mutable std::mutex listMutex;
  mutable std::vector<PhStillCameraInfo> listed;
  mutable Clock::time_point listedAt{};

  // Run on the camera thread and wait. False when it is not open, or closed
  // before the request could run.
  bool run(std::function<void(PhStillCamera &)> fn) {
    auto pending = std::make_shared<Request>();
    pending->fn = std::move(fn);
    std::unique_lock<std::mutex> lock(mutex);
    if (!open)
      return false;
    requests.push_back(pending);
    wake.notify_all();
    finished.wait(lock, [&] { return pending->done; });
    return pending->ran;
  }

  void abandonRequests() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      for (auto &request : requests)
        request->done = true; // `ran` stays false: the caller sees failure
      requests.clear();
    }
    finished.notify_all();
  }

  PhStillCaptureResult takePicture() {
    std::string directory;
    bool keep;
    {
      std::lock_guard<std::mutex> lock(mutex);
      directory = saveDirectory;
      keep = keepOnCamera;
    }
    PhStillCaptureResult result;
    std::vector<PhStillPhoto> photos;
    if (!run([&](PhStillCamera &camera) {
          result.ok = camera.capture(keep, photos, result.error);
        })) {
      result.ok = false;
      result.error = owner->getStatus().message;
      return result;
    }
    if (!result.ok)
      return result;
    // Off the camera thread: a 24 MP JPEG takes longer to decode than a live
    // view frame takes to arrive, and the waiter is a worker anyway.
    save(directory, photos, result);
    for (const auto &file : photos) {
      if (auto image = decodeJpeg(file.data)) {
        result.image = std::move(image);
        break;
      }
    }
    if (result.image) {
      PhCameraFrame frame;
      frame.image = result.image;
      photo->publish(std::move(frame));
    }
    return result;
  }

  void save(const std::string &directory,
            const std::vector<PhStillPhoto> &files,
            PhStillCaptureResult &result) {
    if (directory.empty())
      return;
    const std::filesystem::path root = PhFilePath::resolve(directory);
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    if (ec) {
      result.ok = false;
      result.error =
          std::format("Could not make {}: {}", root.string(), ec.message());
      return;
    }
    for (const auto &file : files) {
      const std::filesystem::path path = uniquePath(root, file.fileName);
      if (!writeFile(path, file.data)) {
        result.ok = false;
        result.error = std::format("Could not write {}", path.string());
        return;
      }
      result.paths.push_back(path.string());
    }
  }

  void refreshControls(PhStillCamera &handle) {
    auto now = handle.controls();
    std::lock_guard<std::mutex> lock(mutex);
    controls = std::move(now);
  }

  // Send what differs from the body. Setting a control makes the body report a
  // change, which reads the list and comes back here, so a value already there
  // must not be sent again. Nor one it does not offer now, which is often the
  // mode dial (no aperture in P): it stays authored and goes out when the
  // choices move.
  void applyControls(PhStillCamera &handle) {
    std::vector<std::pair<std::string, std::string>> send;
    {
      std::lock_guard<std::mutex> lock(mutex);
      for (const auto &name : pendingControls) {
        auto it = authored.find(name);
        if (it == authored.end() || it->second.empty())
          continue;
        const std::string &value = it->second;
        auto known =
            std::ranges::find(controls, name, &PhStillCameraControl::name);
        if (known != controls.end()) {
          if (known->value == value) {
            refused.erase(name);
            continue;
          }
          if (!known->choices.empty() &&
              std::ranges::find(known->choices, value) ==
                  known->choices.end()) {
            noteRefused(name, value, "the body does not offer it now");
            continue;
          }
        }
        send.emplace_back(name, value);
      }
      pendingControls.clear();
    }
    if (send.empty())
      return;
    for (const auto &[name, value] : send) {
      std::string error;
      const bool ok = handle.setControl(name, value, error);
      std::lock_guard<std::mutex> lock(mutex);
      if (ok)
        refused.erase(name);
      else
        noteRefused(name, value, error);
    }
    refreshControls(handle);
  }

  // Once per value: this is asked again every time the dial moves.
  void noteRefused(const std::string &name, const std::string &value,
                   const std::string &why) {
    std::string &last = refused[name];
    if (last == value)
      return;
    last = value;
    PH_LOG_WARN("still camera: {} = '{}' not set: {}", name, value, why);
  }

  void requestAllControls() {
    std::lock_guard<std::mutex> lock(mutex);
    for (const auto &[name, value] : authored)
      if (!value.empty())
        pendingControls.insert(name);
  }

  // A request or a control to send cuts it short.
  void waitFor(Clock::duration time) {
    std::unique_lock<std::mutex> lock(mutex);
    wake.wait_for(lock, time, [&] {
      return !requests.empty() || !pendingControls.empty();
    });
  }

  std::string controlListStr(const char *name,
                             const std::string &chosen) const {
    std::vector<PhStillCameraControl> known;
    {
      std::lock_guard<std::mutex> lock(mutex);
      known = controls;
    }
    std::string list = "\tAs set on the camera";
    bool listed = chosen.empty();
    for (const auto &control : known) {
      if (control.name != name)
        continue;
      if (!control.value.empty())
        list = std::format("\tAs set on the camera ({})", control.value);
      for (const auto &choice : control.choices) {
        list += "\n" + choice + "\t" + choice;
        listed = listed || choice == chosen;
      }
    }
    if (!listed)
      list += "\n" + chosen + "\t" + chosen + " (not available now)";
    return list;
  }

  std::string authoredValue(const char *name) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = authored.find(name);
    return it == authored.end() ? std::string() : it->second;
  }

  void setAuthored(const char *name, const std::string &value) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      std::string &slot = authored[name];
      if (slot == value)
        return;
      slot = value;
      pendingControls.insert(name);
    }
    wake.notify_all();
    owner->notifyPropertyChanged(name);
  }
};

namespace {

// The camera as the device's thread runs it. A turn takes the requests first,
// then the controls to send, then the camera's events, then one live view
// frame: a shutter press waits behind no more than one frame.
class StillDriver final : public PhDeviceResource::Driver {
public:
  using Impl = PhStillCameraResource::Impl;

  StillDriver(Impl &impl, PhStatus &status,
              std::unique_ptr<PhStillCamera> handle, std::string claimed,
              std::string name)
      : _impl(impl), _status(status), _handle(std::move(handle)),
        _claimed(std::move(claimed)), _name(std::move(name)) {
    _impl.requestAllControls();
    {
      std::lock_guard<std::mutex> lock(_impl.mutex);
      _impl.open = true;
    }
    _impl.refreshControls(*_handle);
    _controlsReadAt = Clock::now();
  }

  ~StillDriver() override {
    if (_liveViewOn) {
      std::string ignored;
      _handle->setLiveView(false, ignored);
    }
    {
      std::lock_guard<std::mutex> lock(_impl.mutex);
      _impl.open = false;
    }
    _impl.abandonRequests();
    _handle.reset();
    unclaim(_claimed);
  }

  std::string describe() const override { return _name; }

  bool pump(std::chrono::milliseconds) override {
    bool wantLive;
    {
      std::lock_guard<std::mutex> lock(_impl.mutex);
      wantLive = _impl.wantLiveView;
    }
    for (;;) {
      std::shared_ptr<Impl::Request> request;
      {
        std::lock_guard<std::mutex> lock(_impl.mutex);
        if (_impl.requests.empty())
          break;
        request = _impl.requests.front();
        _impl.requests.erase(_impl.requests.begin());
      }
      request->fn(*_handle);
      {
        std::lock_guard<std::mutex> lock(_impl.mutex);
        request->done = true;
        request->ran = true;
      }
      _impl.finished.notify_all();
    }

    _impl.applyControls(*_handle);

    bool changed = false;
    std::string error;
    if (!_handle->poll(changed, error)) {
      _status.error(std::format("{} went away: {}", _name, error));
      return false;
    }
    _controlsDirty = _controlsDirty || changed;
    if (_controlsDirty &&
        Clock::now() - _controlsReadAt >= kControlRefreshInterval) {
      _controlsDirty = false;
      _controlsReadAt = Clock::now();
      _impl.refreshControls(*_handle);
      // What was refused may be allowed now.
      _impl.requestAllControls();
    }

    // Once per reason, since a stopped live view is asked again and again.
    auto liveViewFailed = [&](const std::string &why) {
      if (why != _lastLiveViewError)
        PH_LOG_WARN("still camera: {}: no live view: {}", _name, why);
      _lastLiveViewError = why;
      _liveViewFailures = 0;
      _nextLiveViewAttempt = Clock::now() + kLiveViewRetryInterval;
      _status.warning(std::format("{}: no live view: {}", _name, why));
    };

    if (wantLive != _liveViewOn &&
        (!wantLive || Clock::now() >= _nextLiveViewAttempt)) {
      const bool ok = _handle->setLiveView(wantLive, error);
      if (ok)
        _liveViewFailures = 0;
      else if (wantLive)
        liveViewFailed(error);
      _liveViewOn = wantLive && ok;
    }

    if (!_liveViewOn) {
      _impl.waitFor(kIdlePoll);
      return true;
    }

    switch (_handle->grabLiveView(_jpeg, error)) {
    case PhStillGrab::Frame:
      _liveViewFailures = 0;
      if (!_lastLiveViewError.empty())
        _status.ok(_name);
      _lastLiveViewError.clear();
      if (auto image = decodeJpeg(_jpeg)) {
        PhCameraFrame frame;
        frame.intrinsics.width = image->width();
        frame.intrinsics.height = image->height();
        frame.image = std::move(image);
        _impl.liveView->publish(std::move(frame));
      }
      break;
    case PhStillGrab::NotReady:
      _impl.waitFor(kNotReadyWait);
      break;
    case PhStillGrab::Failed:
      // Many bodies stop live view on their own (the shutter button on the
      // body, a sensor clean), so off and on again rather than giving up.
      if (++_liveViewFailures >= kLiveViewFailures) {
        liveViewFailed(error);
        std::string ignored;
        _handle->setLiveView(false, ignored);
        _liveViewOn = false;
      }
      _impl.waitFor(kIdlePoll);
      break;
    }
    return true;
  }

private:
  Impl &_impl;
  PhStatus &_status;
  std::unique_ptr<PhStillCamera> _handle;
  std::string _claimed;
  std::string _name;
  bool _liveViewOn = false;
  int _liveViewFailures = 0;
  Clock::time_point _nextLiveViewAttempt{};
  std::string _lastLiveViewError;
  bool _controlsDirty = false;
  Clock::time_point _controlsReadAt{};
  std::vector<uint8_t> _jpeg;
};

} // namespace

PhStillCameraResource::PhStillCameraResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->liveView, _impl->photo});
  setServices({std::make_shared<Impl::Access>(_impl)});
}

PhStillCameraResource::~PhStillCameraResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhStillCameraResource::openDriver(std::string &why) {
  std::string wanted;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    wanted = _impl->camera;
  }
  const auto cameras = listCameras();
  const PhStillCameraInfo *which = resolveCamera(cameras, wanted);
  if (!which) {
    why = wanted.empty() ? std::string("No camera connected")
                         : std::format("{} is not connected", wanted);
    return nullptr;
  }
  if (!claim(which->id)) {
    why = std::format("{} is used by another asset", which->name);
    return nullptr;
  }
  auto handle = openCamera(*which, why);
  if (!handle) {
    unclaim(which->id);
    return nullptr;
  }
  return std::make_unique<StillDriver>(*_impl, status(), std::move(handle),
                                       which->id, which->name);
}

std::string PhStillCameraResource::getCamera() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->camera;
}

void PhStillCameraResource::setCamera(const std::string &id) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->camera == id)
      return;
    _impl->camera = id;
  }
  restartDriver();
  notifyPropertyChanged("camera");
}

std::string PhStillCameraResource::getCameraListStr() const {
  std::vector<PhStillCameraInfo> cameras;
  {
    std::lock_guard<std::mutex> lock(_impl->listMutex);
    if (_impl->listedAt == Clock::time_point{} ||
        Clock::now() - _impl->listedAt >= kListCacheTime) {
      _impl->listed = listCameras();
      _impl->listedAt = Clock::now();
    }
    cameras = _impl->listed;
  }
  const std::string chosen = getCamera();
  std::string list = "\tFirst one connected";
  bool found = chosen.empty();
  for (const auto &camera : cameras) {
    list += "\n" + camera.id + "\t" + camera.name;
    found = found || camera.id == chosen;
  }
  if (!found)
    list += "\n" + chosen + "\t" + chosen + " (not connected)";
  return list;
}

bool PhStillCameraResource::getLiveView() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->wantLiveView;
}

void PhStillCameraResource::setLiveView(bool on) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->wantLiveView == on)
      return;
    _impl->wantLiveView = on;
  }
  _impl->wake.notify_all();
  notifyPropertyChanged("liveView");
}

std::string PhStillCameraResource::getSaveDirectory() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->saveDirectory;
}

void PhStillCameraResource::setSaveDirectory(const std::string &directory) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->saveDirectory == directory)
      return;
    _impl->saveDirectory = directory;
  }
  notifyPropertyChanged("saveDirectory");
}

bool PhStillCameraResource::getKeepOnCamera() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->keepOnCamera;
}

void PhStillCameraResource::setKeepOnCamera(bool keep) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (_impl->keepOnCamera == keep)
      return;
    _impl->keepOnCamera = keep;
  }
  notifyPropertyChanged("keepOnCamera");
}

std::string PhStillCameraResource::getIso() const {
  return _impl->authoredValue(PhStillControl::kIso);
}
void PhStillCameraResource::setIso(const std::string &value) {
  _impl->setAuthored(PhStillControl::kIso, value);
}
std::string PhStillCameraResource::getIsoListStr() const {
  return _impl->controlListStr(PhStillControl::kIso, getIso());
}

std::string PhStillCameraResource::getAperture() const {
  return _impl->authoredValue(PhStillControl::kAperture);
}
void PhStillCameraResource::setAperture(const std::string &value) {
  _impl->setAuthored(PhStillControl::kAperture, value);
}
std::string PhStillCameraResource::getApertureListStr() const {
  return _impl->controlListStr(PhStillControl::kAperture, getAperture());
}

std::string PhStillCameraResource::getShutterSpeed() const {
  return _impl->authoredValue(PhStillControl::kShutterSpeed);
}
void PhStillCameraResource::setShutterSpeed(const std::string &value) {
  _impl->setAuthored(PhStillControl::kShutterSpeed, value);
}
std::string PhStillCameraResource::getShutterSpeedListStr() const {
  return _impl->controlListStr(PhStillControl::kShutterSpeed,
                               getShutterSpeed());
}

std::string PhStillCameraResource::getExposureCompensation() const {
  return _impl->authoredValue(PhStillControl::kExposureCompensation);
}
void PhStillCameraResource::setExposureCompensation(const std::string &value) {
  _impl->setAuthored(PhStillControl::kExposureCompensation, value);
}
std::string PhStillCameraResource::getExposureCompensationListStr() const {
  return _impl->controlListStr(PhStillControl::kExposureCompensation,
                               getExposureCompensation());
}

std::string PhStillCameraResource::getWhiteBalance() const {
  return _impl->authoredValue(PhStillControl::kWhiteBalance);
}
void PhStillCameraResource::setWhiteBalance(const std::string &value) {
  _impl->setAuthored(PhStillControl::kWhiteBalance, value);
}
std::string PhStillCameraResource::getWhiteBalanceListStr() const {
  return _impl->controlListStr(PhStillControl::kWhiteBalance,
                               getWhiteBalance());
}

std::vector<PhStillCameraControl> PhStillCameraResource::getControls() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->controls;
}

bool PhStillCameraResource::setControl(const std::string &name,
                                       const std::string &value) {
  bool ok = false;
  std::string error;
  if (!_impl->run([&](PhStillCamera &camera) {
        ok = camera.setControl(name, value, error);
        if (ok)
          _impl->refreshControls(camera);
      })) {
    PH_LOG_WARN("still camera: {} not set: {}", name, getStatus().message);
    return false;
  }
  if (!ok)
    PH_LOG_WARN("still camera: {} = '{}' not set: {}", name, value, error);
  return ok;
}

std::string PhStillCameraResource::takePhoto() {
  const PhStillCaptureResult result = _impl->takePicture();
  if (!result.ok) {
    PH_LOG_WARN("still camera: no picture: {}", result.error);
    return {};
  }
  return result.paths.empty() ? std::string() : result.paths.front();
}

PH_REGISTRATION {
  // No constructor: what can be created is a plugin's camera type.
  PhType<PhStillCameraResource>("StillCameraResource")
      .module("Resource")
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "camera")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      // A picture to preview live, and so a source for a Media Player.
      .type_meta(PhMeta::AssetPreview, "media")
      .method("getCameraListStr", &PhStillCameraResource::getCameraListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("camera", &PhStillCameraResource::getCamera,
                &PhStillCameraResource::setCamera)
      .meta("options_method", "getCameraListStr")
      .meta(PhMeta::Description,
            "Which camera. Empty takes the first one that no other asset is "
            "using.")
      .property("liveView", &PhStillCameraResource::getLiveView,
                &PhStillCameraResource::setLiveView)
      .meta(PhMeta::Description,
            "Publish the body's preview on the Live View sensor. While on, the "
            "mirror is up and the battery goes faster.")
      .property("saveDirectory", &PhStillCameraResource::getSaveDirectory,
                &PhStillCameraResource::setSaveDirectory)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathMode, "directory")
      .meta(PhMeta::Description,
            "Where pictures are saved. Empty saves nothing: the picture is "
            "only on the Photo sensor, and a RAW is lost.")
      .property("keepOnCamera", &PhStillCameraResource::getKeepOnCamera,
                &PhStillCameraResource::setKeepOnCamera)
      .meta(PhMeta::Description, "Write to the card as well.")
      .method("getIsoListStr", &PhStillCameraResource::getIsoListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("iso", &PhStillCameraResource::getIso,
                &PhStillCameraResource::setIso)
      .meta("options_method", "getIsoListStr")
      .meta(PhMeta::Description, "Sensitivity. Empty leaves it to the body.")
      .method("getApertureListStr", &PhStillCameraResource::getApertureListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("aperture", &PhStillCameraResource::getAperture,
                &PhStillCameraResource::setAperture)
      .meta("options_method", "getApertureListStr")
      .meta(PhMeta::Description, "F-number. Only Av and M let it be set: the "
                                 "body's mode dial decides.")
      .method("getShutterSpeedListStr",
              &PhStillCameraResource::getShutterSpeedListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("shutterSpeed", &PhStillCameraResource::getShutterSpeed,
                &PhStillCameraResource::setShutterSpeed)
      .meta("options_method", "getShutterSpeedListStr")
      .meta(PhMeta::Description, "Exposure time. Only Tv and M let it be set: "
                                 "the body's mode dial decides.")
      .method("getExposureCompensationListStr",
              &PhStillCameraResource::getExposureCompensationListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("exposureCompensation",
                &PhStillCameraResource::getExposureCompensation,
                &PhStillCameraResource::setExposureCompensation)
      .meta("options_method", "getExposureCompensationListStr")
      .meta(PhMeta::Description,
            "Exposure compensation, in stops. Has no effect in M.")
      .method("getWhiteBalanceListStr",
              &PhStillCameraResource::getWhiteBalanceListStr)
      .meta(PhMeta::ReadOnly, true)
      .property("whiteBalance", &PhStillCameraResource::getWhiteBalance,
                &PhStillCameraResource::setWhiteBalance)
      .meta("options_method", "getWhiteBalanceListStr")
      .meta(PhMeta::Description, "White balance. Empty leaves it to the body.")
      .method("getControls", &PhStillCameraResource::getControls)
      .meta(PhMeta::ReadOnly, true)
      .meta(
          PhMeta::Description,
          "Everything the body has, under the SDK's own names, with what each "
          "can be set to now. The list moves with the mode dial.")
      .method("setControl", &PhStillCameraResource::setControl)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "Set anything getControls lists, once, now. Not saved with the "
            "asset.")
      .method("takePhoto", &PhStillCameraResource::takePhoto)
      .meta(PhMeta::Description,
            "Fire the shutter and wait for the picture. The first file's path, "
            "empty on failure.");
}
