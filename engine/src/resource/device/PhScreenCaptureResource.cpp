#include "resource/device/PhScreenCaptureResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "core/PhImage.hpp"
#include "core/PhObjectMeta.hpp"
#include "device/screen/PhScreenCapture.hpp"
#include "math/PhRandom.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhCredentialSettings.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace {

std::string secretOf(const std::string &choice) {
  return "Screen Capture " + choice;
}

// What the system gave last for each choice, shared by the assets that have the
// same one (a copy of an asset). It is good for being asked with once, by one
// of them; the settings know the next only later (phSetSecret).
struct Kept {
  std::optional<std::string> token;
  bool asking = false;
};
std::mutex g_keptMutex;
std::map<std::string, Kept> g_kept;

std::string tokenOf(const std::string &choice) {
  if (choice.empty())
    return {};
  {
    std::lock_guard lock(g_keptMutex);
    if (const auto &token = g_kept[choice].token)
      return *token;
  }
  return phSecret(secretOf(choice)).value_or("");
}
void keepToken(const std::string &choice, const std::string &token) {
  if (choice.empty() || tokenOf(choice) == token)
    return;
  {
    std::lock_guard lock(g_keptMutex);
    g_kept[choice].token = token;
  }
  phSetSecret(secretOf(choice), token);
}

// The right to ask with a choice's token; one asset has it at a time.
class Asking {
public:
  explicit Asking(std::string choice) : _choice(std::move(choice)) {
    std::lock_guard lock(g_keptMutex);
    _mine = !std::exchange(g_kept[_choice].asking, true);
  }
  ~Asking() {
    std::lock_guard lock(g_keptMutex);
    if (_mine)
      g_kept[_choice].asking = false;
  }
  Asking(const Asking &) = delete;
  Asking &operator=(const Asking &) = delete;
  explicit operator bool() const { return _mine; }

private:
  std::string _choice;
  bool _mine = false;
};

} // namespace

struct PhScreenCaptureResource::Impl {
  PhScreenCaptureResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> color =
      std::make_shared<PhCameraSensor>("Color");

  mutable std::mutex mutex;
  std::string choice;
  bool cursor = true;
  float maxRate = 60.0f;
  PhScreenCrop crop;
  // What was granted and is not in use: just chosen, or of a system that
  // remembers nothing, where it is all there is.
  std::shared_ptr<PhScreenGrant> grant;

  // Counts up whenever a question that is open is no longer wanted.
  std::atomic<uint64_t> wanted{0};
  std::atomic<bool> inUse{false};
  std::atomic<bool> choosing{false};
  std::jthread chooser;

  void stopChoosing() {
    std::jthread ending = std::move(chooser);
    if (ending.joinable())
      ending.request_stop();
  }

  void askToChoose(const std::string &why) {
    owner->statusReporter().info(why, {"choose"});
  }
};

namespace {

class ScreenDriver final : public PhDeviceResource::Driver {
public:
  ScreenDriver(std::unique_ptr<PhScreenCapture> capture, PhStatus &status,
               std::function<void()> ended)
      : _capture(std::move(capture)), _status(status),
        _ended(std::move(ended)) {}

  bool pump(std::chrono::milliseconds budget) override {
    switch (_capture->pump(budget)) {
    case PhScreenCapture::State::Running:
      break;
    case PhScreenCapture::State::Ended:
      _ended();
      return false;
    case PhScreenCapture::State::Failed:
      _status.error(_capture->error());
      return false;
    }
    if (_capture->width() > 0)
      _status.ok(describe());
    else
      _status.info("Waiting for the first picture.");
    return true;
  }
  std::string describe() const override {
    return _capture->width() > 0
               ? std::format("{} x {}", _capture->width(), _capture->height())
               : "a screen";
  }
  bool streams() const override { return _capture->width() > 0; }
  PhScreenCapture &capture() { return *_capture; }

private:
  std::unique_ptr<PhScreenCapture> _capture;
  PhStatus &_status;
  std::function<void()> _ended;
};

} // namespace

PhScreenCaptureResource::PhScreenCaptureResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->color});
}

PhScreenCaptureResource::~PhScreenCaptureResource() {
  _impl->inUse = false;
  _impl->stopChoosing();
  stopDriver();
}

void PhScreenCaptureResource::onEnable() {
  _impl->inUse = true;
  PhDeviceResource::onEnable();
}

void PhScreenCaptureResource::onDisable() {
  _impl->inUse = false; // its thread may be waiting for the desktop
  PhDeviceResource::onDisable();
}

void PhScreenCaptureResource::choose() {
  if (_impl->choosing.exchange(true))
    return; // its window is open
  if (choice().empty())
    setChoice(PhRandom::randId());
  _impl->stopChoosing();
  _impl->chooser = std::jthread([this](std::stop_token stop) {
    PhScreenCapture::Request request;
    request.cursor = showsCursor();
    std::string why;
    auto grant = PhScreenCapture::ask(
        request, [&] { return !stop.stop_requested(); }, why);
    if (grant) {
      keepToken(choice(), grant->token());
      // The desktop shows that a screen is captured for as long as it is held:
      // unused, it is let go of where it can be asked for again.
      if (_impl->inUse || grant->token().empty()) {
        std::lock_guard lock(_impl->mutex);
        _impl->grant = grant;
      }
      ++_impl->wanted;
      restartDriver();
    } else if (!why.empty()) {
      refuseUntilChanged(why, {"choose"});
    }
    _impl->choosing = false;
  });
}

bool PhScreenCaptureResource::isChoosing() const { return _impl->choosing; }

void PhScreenCaptureResource::forget() {
  _impl->stopChoosing();
  keepToken(choice(), {});
  {
    std::lock_guard lock(_impl->mutex);
    _impl->grant.reset();
  }
  ++_impl->wanted;
  restartDriver();
}

std::unique_ptr<PhDeviceResource::Driver>
PhScreenCaptureResource::openDriver(std::string &why) {
  std::shared_ptr<PhScreenGrant> grant;
  PhScreenCapture::Request request;
  const uint64_t wanted = _impl->wanted;
  const auto waiting = [&] { return _impl->inUse && _impl->wanted == wanted; };
  {
    std::lock_guard lock(_impl->mutex);
    grant = std::exchange(_impl->grant, nullptr);
    request.cursor = _impl->cursor;
  }
  if (!grant) {
    const std::string chosen = choice();
    const Asking asking(chosen);
    if (!asking)
      return nullptr; // a copy of this is at it
    request.token = tokenOf(chosen);
    if (request.token.empty()) {
      _impl->askToChoose("Choose the screen or the window to capture.");
      return nullptr;
    }
    // What went wrong the last time stands until it goes right.
    if (statusReporter().severity() != PhSeverity::Error)
      statusReporter().info("Asking the desktop for what was chosen before.");
    grant = PhScreenCapture::ask(request, waiting, why);
    if (!grant) {
      // Not allowed any more, and not to be asked for over and over.
      if (why.empty() && waiting())
        keepToken(chosen, {});
      return nullptr;
    }
    keepToken(chosen, grant->token());
  }
  auto capture = PhScreenCapture::open(
      grant, request.cursor,
      [sensor = _impl->color](std::shared_ptr<const PhImage> image,
                              int64_t deviceTimeNs) {
        PhCameraFrame frame;
        frame.stamp.deviceTimeNs = deviceTimeNs;
        frame.intrinsics.width = image->width();
        frame.intrinsics.height = image->height();
        frame.image = std::move(image);
        sensor->publish(std::move(frame));
      },
      why);
  if (!capture)
    return nullptr;
  // One that cannot be asked for again is kept for the next time it is used.
  if (grant->token().empty()) {
    std::lock_guard lock(_impl->mutex);
    _impl->grant = grant;
  }
  return std::make_unique<ScreenDriver>(
      std::move(capture), statusReporter(), [this] {
        {
          std::lock_guard lock(_impl->mutex);
          _impl->grant.reset();
        }
        // It would be against their will, or a window that is not there.
        refuseUntilChanged("What it captured was closed, or the capture was "
                           "ended on the desktop.",
                           {"choose"});
      });
}

void PhScreenCaptureResource::applyLiveSettings(Driver &driver) {
  auto *screen = dynamic_cast<ScreenDriver *>(&driver);
  if (!screen)
    return;
  std::lock_guard lock(_impl->mutex);
  screen->capture().setCrop(_impl->crop);
  screen->capture().setMaxRate(_impl->maxRate);
}

std::string PhScreenCaptureResource::choice() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->choice;
}
void PhScreenCaptureResource::setChoice(const std::string &choice) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->choice == choice)
      return;
    _impl->choice = choice;
  }
  ++_impl->wanted;
  restartDriver();
  notifyPropertyChanged("choice");
}

bool PhScreenCaptureResource::showsCursor() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->cursor;
}
void PhScreenCaptureResource::setShowsCursor(bool shows) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->cursor == shows)
      return;
    _impl->cursor = shows;
  }
  // Asked for along with the capture.
  ++_impl->wanted;
  restartDriver();
  notifyPropertyChanged("showCursor");
}

float PhScreenCaptureResource::maxRate() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->maxRate;
}
void PhScreenCaptureResource::setMaxRate(float perSecond) {
  perSecond = std::clamp(perSecond, 0.0f, 1000.0f);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->maxRate == perSecond)
      return;
    _impl->maxRate = perSecond;
  }
  applyLiveSettingsSoon();
  notifyPropertyChanged("maxRate");
}

#define PH_SCREEN_CROP(Getter, Setter, member, name)                           \
  int PhScreenCaptureResource::Getter() const {                                \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->crop.member;                                                 \
  }                                                                            \
  void PhScreenCaptureResource::Setter(int pixels) {                           \
    pixels = std::max(pixels, 0);                                              \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->crop.member == pixels)                                        \
        return;                                                                \
      _impl->crop.member = pixels;                                             \
    }                                                                          \
    applyLiveSettingsSoon();                                                   \
    notifyPropertyChanged(name);                                               \
  }

PH_SCREEN_CROP(cropLeft, setCropLeft, left, "cropLeft")
PH_SCREEN_CROP(cropTop, setCropTop, top, "cropTop")
PH_SCREEN_CROP(cropRight, setCropRight, right, "cropRight")
PH_SCREEN_CROP(cropBottom, setCropBottom, bottom, "cropBottom")

#undef PH_SCREEN_CROP

PH_REGISTRATION {
  using C = PhScreenCaptureResource;
  PhType<C>("ScreenCaptureResource")
      .module("Resource")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "Screen Capture")
      .typeMeta(PhMeta::AssetIcon, "window")
      .typeMeta(PhMeta::AssetColor, "#3ec7a6")
      .typeMeta(PhMeta::AssetPreview, "media")
      .typeMeta(PhMeta::Description,
                "A screen or a window of this machine, live. Show it wherever "
                "a camera goes: a Media Player, a texture.")
      .method("choose", &C::choose)
      .meta(PhMeta::AssetAction, "Choose Screen or Window...")
      .meta(PhMeta::Description,
            "Opens the system's window to choose what is captured. This "
            "machine remembers it, where the system lets it: macOS does once "
            "the application is allowed Screen Recording (System Settings, "
            "Privacy & Security).")
      .method("forget", &C::forget)
      .meta(PhMeta::AssetAction, "Forget What Was Chosen")
      .meta(PhMeta::Description, "Captures nothing until it is chosen anew.")
      .property("showCursor", &C::showsCursor, &C::setShowsCursor)
      .meta(PhMeta::Description, "The mouse pointer is in the picture.")
      .property("maxRate", &C::maxRate, &C::setMaxRate)
      .meta(PhMeta::Unit, "fps")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1000)
      .meta(PhMeta::Description,
            "Pictures a second at most; 0 is as many as the screen has. Where "
            "nothing moves there are none, and the last one stays.")
      .property("cropLeft", &C::cropLeft, &C::setCropLeft)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description, "What is left out at this edge.")
      .property("cropTop", &C::cropTop, &C::setCropTop)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Unit, "px")
      .property("cropRight", &C::cropRight, &C::setCropRight)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Unit, "px")
      .property("cropBottom", &C::cropBottom, &C::setCropBottom)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Unit, "px")
      .property("choice", &C::choice, &C::setChoice)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "What this machine remembers the choice under, among its "
            "Credentials.");
}
