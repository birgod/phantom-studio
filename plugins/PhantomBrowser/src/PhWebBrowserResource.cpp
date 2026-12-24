#include "PhWebBrowserResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <media/PhMediaService.hpp>
#include <reflection/PhReflection.hpp>
#include "PhBrowserPage.hpp"

#include <algorithm>
#include <iterator>
#include <mutex>

namespace {
// What a GPU takes as one texture.
constexpr int kLargest = 8192;
} // namespace

struct PhWebBrowserResource::Impl {
  std::string url;
  PhBrowserPage::Settings settings;
  float volume = 1.0f;
  bool mute = false;
  std::string audioBus;

  mutable std::mutex mutex; // who reads the page is on other threads
  std::shared_ptr<PhBrowserPage> page;
  std::vector<std::weak_ptr<PhBrowserListener>> listeners;

  void hear(const PhBrowserMessage &message) {
    std::vector<std::shared_ptr<PhBrowserListener>> all;
    {
      std::lock_guard lock(mutex);
      std::erase_if(listeners, [](const auto &one) { return one.expired(); });
      for (const auto &one : listeners)
        if (auto held = one.lock())
          all.push_back(std::move(held));
    }
    for (const auto &one : all)
      one->hear(message);
  }

  std::shared_ptr<PhBrowserPage> current() const {
    std::lock_guard lock(mutex);
    return page;
  }
  void apply() const {
    if (const auto open = current())
      open->setSettings(settings);
  }
  void applySound() const {
    if (const auto open = current())
      open->setSound(audioBus, volume, mute);
  }
};

PhWebBrowserResource::PhWebBrowserResource() : _impl(std::make_unique<Impl>()) {
  // Read as a media source (sound with the picture), not as a sensor.
  setServices(
      {std::make_shared<PhMediaService>([this] { return openSource(); })});
}

PhWebBrowserResource::~PhWebBrowserResource() {
  if (const auto page = _impl->current()) {
    page->stopTelling();
    page->close();
  }
}

std::shared_ptr<PhMediaSource> PhWebBrowserResource::openSource() const {
  return _impl->current();
}

std::shared_ptr<PhBrowserPage> PhWebBrowserResource::page() const {
  return _impl->current();
}

std::vector<PhBrowserMessage> PhBrowserListener::take() {
  std::lock_guard lock(_mutex);
  std::vector<PhBrowserMessage> all(std::make_move_iterator(_heard.begin()),
                                    std::make_move_iterator(_heard.end()));
  _heard.clear();
  return all;
}

void PhBrowserListener::hear(const PhBrowserMessage &message) {
  // Nobody has listened for a while: the newest are what there is to know.
  constexpr size_t kMost = 4096;
  if (!_name.empty() && message.name != _name)
    return;
  std::lock_guard lock(_mutex);
  if (_heard.size() >= kMost)
    _heard.pop_front();
  _heard.push_back(message);
}

std::shared_ptr<PhBrowserListener>
PhWebBrowserResource::listen(const std::string &name) const {
  auto listener = std::make_shared<PhBrowserListener>(name);
  std::lock_guard lock(_impl->mutex);
  _impl->listeners.push_back(listener);
  return listener;
}

void PhWebBrowserResource::onEnable() {
  if (!_impl->current()) {
    // Read again: the file may have been missing the last time.
    _impl->settings.address = PhBrowserAddress::of(_impl->url);
    auto page = std::make_shared<PhBrowserPage>(
        _impl->settings,
        PhBrowserPage::Listener{
            [this](const PhBrowserPage::State &state) {
              statusReporter().report(state.status);
            },
            [this](const PhBrowserMessage &message) { _impl->hear(message); }});
    page->setSound(_impl->audioBus, _impl->volume, _impl->mute);
    {
      std::lock_guard lock(_impl->mutex);
      _impl->page = page;
    }
    page->open();
  }
  PhDeviceResource::onEnable();
}

void PhWebBrowserResource::onDisable() {
  std::shared_ptr<PhBrowserPage> page;
  {
    std::lock_guard lock(_impl->mutex);
    page = std::move(_impl->page);
  }
  if (page) {
    page->stopTelling();
    page->close();
  }
  statusReporter().notInUse();
  PhDeviceResource::onDisable();
}

std::string PhWebBrowserResource::url() const { return _impl->url; }
void PhWebBrowserResource::setUrl(const std::string &url) {
  if (_impl->url == url)
    return;
  _impl->url = url;
  _impl->settings.address = PhBrowserAddress::of(url);
  _impl->apply();
  notifyPropertyChanged("url");
}

int PhWebBrowserResource::width() const { return _impl->settings.width; }
void PhWebBrowserResource::setWidth(int width) {
  width = std::clamp(width, 1, kLargest);
  if (_impl->settings.width == width)
    return;
  _impl->settings.width = width;
  _impl->apply();
  notifyPropertyChanged("width");
}

int PhWebBrowserResource::height() const { return _impl->settings.height; }
void PhWebBrowserResource::setHeight(int height) {
  height = std::clamp(height, 1, kLargest);
  if (_impl->settings.height == height)
    return;
  _impl->settings.height = height;
  _impl->apply();
  notifyPropertyChanged("height");
}

float PhWebBrowserResource::scale() const { return _impl->settings.scale; }
void PhWebBrowserResource::setScale(float scale) {
  scale = std::clamp(scale, 0.25f, 5.0f);
  if (_impl->settings.scale == scale)
    return;
  _impl->settings.scale = scale;
  _impl->apply();
  notifyPropertyChanged("scale");
}

float PhWebBrowserResource::maxRate() const { return _impl->settings.rate; }
void PhWebBrowserResource::setMaxRate(float perSecond) {
  perSecond = std::clamp(perSecond, 1.0f, 60.0f);
  if (_impl->settings.rate == perSecond)
    return;
  _impl->settings.rate = perSecond;
  _impl->apply();
  notifyPropertyChanged("maxRate");
}

bool PhWebBrowserResource::isTransparent() const {
  return _impl->settings.transparent;
}
void PhWebBrowserResource::setTransparent(bool transparent) {
  if (_impl->settings.transparent == transparent)
    return;
  _impl->settings.transparent = transparent;
  _impl->apply();
  notifyPropertyChanged("transparent");
}

float PhWebBrowserResource::volume() const { return _impl->volume; }
void PhWebBrowserResource::setVolume(float volume) {
  volume = std::clamp(volume, 0.0f, 4.0f);
  if (_impl->volume == volume)
    return;
  _impl->volume = volume;
  _impl->applySound();
  notifyPropertyChanged("volume");
}

bool PhWebBrowserResource::isMuted() const { return _impl->mute; }
void PhWebBrowserResource::setMuted(bool mute) {
  if (_impl->mute == mute)
    return;
  _impl->mute = mute;
  _impl->applySound();
  notifyPropertyChanged("mute");
}

std::string PhWebBrowserResource::audioBus() const { return _impl->audioBus; }
void PhWebBrowserResource::setAudioBus(const std::string &bus) {
  if (_impl->audioBus == bus)
    return;
  _impl->audioBus = bus;
  _impl->applySound();
  notifyPropertyChanged("audioBus");
}

void PhWebBrowserResource::reload() {
  // A file that was missing may be there by now.
  _impl->settings.address = PhBrowserAddress::of(_impl->url);
  _impl->apply();
  if (const auto page = _impl->current())
    page->reload();
}

void PhWebBrowserResource::back() {
  if (const auto page = _impl->current())
    page->goBack();
}
void PhWebBrowserResource::forward() {
  if (const auto page = _impl->current())
    page->goForward();
}
void PhWebBrowserResource::home() {
  if (const auto page = _impl->current())
    page->goHome();
}

std::string PhWebBrowserResource::title() const {
  const auto page = _impl->current();
  return page ? page->state().title : std::string();
}

std::string PhWebBrowserResource::address() const {
  const auto page = _impl->current();
  return page ? page->state().address : std::string();
}

bool PhWebBrowserResource::isLoading() const {
  const auto page = _impl->current();
  return page && page->state().loading;
}

PH_REGISTRATION {
  using C = PhWebBrowserResource;
  PhType<C>("WebBrowserResource")
      .module("Browser")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Media")
      .typeMeta(PhMeta::Label, "Web Browser")
      .typeMeta(PhMeta::AssetIcon, "globe")
      .typeMeta(PhMeta::AssetColor, "#4fc1ff")
      .typeMeta(PhMeta::AssetPreview, "media")
      .typeMeta(PhMeta::Description,
                "A web page, live: a site, or an HTML file of the project. "
                "Show it wherever a camera goes: a Media Player, a texture.")
      .method("reload", &C::reload)
      .meta(PhMeta::AssetAction, "Load Again")
      .method("home", &C::home)
      .meta(PhMeta::AssetAction, "Home")
      .meta(PhMeta::Description,
            "Back to the page of the url, wherever links have led.")
      .method("back", &C::back)
      .meta(PhMeta::AssetAction, "Back")
      .method("forward", &C::forward)
      .meta(PhMeta::AssetAction, "Forward")
      .property("url", &C::url, &C::setUrl)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "Web pages (*.html *.htm)")
      .meta(PhMeta::Description,
            "An address (example.com, https://...) or an HTML file. A file's "
            "page may use what else is in the project's assets, and is loaded "
            "again when one of the files it uses changes.")
      .property("width", &C::width, &C::setWidth)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kLargest)
      .property("height", &C::height, &C::setHeight)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kLargest)
      .property("scale", &C::scale, &C::setScale)
      .meta(PhMeta::Min, 0.25)
      .meta(PhMeta::Max, 5)
      .meta(PhMeta::Step, 0.25)
      .meta(PhMeta::Description,
            "How large the page's own pixels are. At 2 everything on it is "
            "twice the size and as sharp, and there is half the room.")
      .property("maxRate", &C::maxRate, &C::setMaxRate)
      .meta(PhMeta::Unit, "fps")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 60)
      .meta(PhMeta::Description,
            "Pictures a second at most. Where nothing moves there are none, "
            "and the last one stays.")
      .property("transparent", &C::isTransparent, &C::setTransparent)
      .meta(PhMeta::Description,
            "What the page leaves without a background is see-through, rather "
            "than white. Changing it loads the page anew.")
      .property("volume", &C::volume, &C::setVolume)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 4)
      .meta(PhMeta::Description,
            "The page is heard once, however many show it.")
      .property("mute", &C::isMuted, &C::setMuted)
      .property("audioBus", &C::audioBus, &C::setAudioBus)
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix its sound goes to. Empty is the one whoever shows it "
            "names, and the master.")
      .readOnlyProperty("title", &C::title)
      .readOnlyProperty("address", &C::address)
      .readOnlyProperty("loading", &C::isLoading);
}
