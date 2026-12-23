#include "resource/audio/PhAudioPluginResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/plugin/PhAudioPluginServer.hpp"
#include "core/PhBase64.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

namespace {

using Members = std::map<std::string, PhVariant>;

// A plugin may have thousands of knobs, one for each key of each channel. The
// panel has rows for the first; a graph and a script reach all.
constexpr size_t kRows = 256;

PhAudioPluginServer *server() {
  return PhEngine::instance().findSubsystem<PhAudioPluginServer>();
}

std::string encoded(const std::vector<uint8_t> &bytes) {
  return phBase64Encode(bytes.data(), bytes.size());
}

} // namespace

struct PhAudioPluginResource::Impl {
  mutable std::mutex mutex;
  std::string plugin;
  mutable std::string state;
  std::map<std::string, std::string> former; // of the plugins it had, by key
  std::shared_ptr<PhAudioPluginInstance> instance;
  std::string why; // there is none

  // The plugin has another state than the one above.
  mutable std::atomic<bool> stale{false};
  std::atomic<bool> loaded{false};
  std::atomic<bool> windowOpen{false};
  PhStatus status;

  // Main thread.
  PhSignal<PhAudioPluginNews>::ConnectionId news = 0;
  PhSignal<PhAudioPluginsChanged>::ConnectionId changes = 0;

  std::shared_ptr<PhAudioPluginInstance> held() const {
    std::lock_guard lock(mutex);
    return instance;
  }

  // Asks the plugin for what it would save. Main thread; elsewhere, what it
  // last said has to do.
  void catchUp() const {
    auto *plugins = server();
    const auto running = held();
    if (!stale || !running || running->isGone() || !plugins ||
        !plugins->isMainThread())
      return;
    stale = false;
    std::string now = encoded(running->state());
    std::lock_guard lock(mutex);
    state = std::move(now);
  }
};

PhAudioPluginResource::PhAudioPluginResource()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhAudioPluginResource::~PhAudioPluginResource() {
  if (const auto running = _impl->held())
    running->news().disconnect(_impl->news);
  if (auto *plugins = server())
    plugins->changed().disconnect(_impl->changes);
}

std::string PhAudioPluginResource::plugin() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->plugin;
}

void PhAudioPluginResource::setPlugin(const std::string &plugin) {
  _impl->catchUp();
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->plugin == plugin)
      return;
    // What was saved of the one says nothing to the other. It is kept for when
    // the choice is undone.
    if (!_impl->plugin.empty()) {
      _impl->former[_impl->plugin] = std::exchange(_impl->state, {});
      if (const auto kept = _impl->former.extract(plugin))
        _impl->state = kept.mapped();
    }
    _impl->plugin = plugin;
  }
  _impl->stale = false;
  notifyPropertyChanged("plugin");
  notifyPropertyChanged("state");
  if (_impl->loaded)
    renew();
}

std::string PhAudioPluginResource::pluginOptions() const {
  auto *plugins = server();
  if (!plugins)
    return {};
  // Not before somebody wants to know: it runs the code of every plugin there
  // is.
  plugins->onMainThread([plugins] { plugins->look(); });
  std::string text;
  for (const PhAudioPluginInfo &info : plugins->library().all())
    text += std::format("{}{}\t{}{}{} ({}, {})", text.empty() ? "" : "\n",
                        info.key(), info.vendor,
                        info.vendor.empty() ? "" : ": ", info.name, info.format,
                        info.instrument ? "instrument" : "effect");
  return text;
}

std::string PhAudioPluginResource::state() const {
  _impl->catchUp();
  std::lock_guard lock(_impl->mutex);
  return _impl->state;
}

void PhAudioPluginResource::setState(const std::string &state) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->state == state && !_impl->stale)
      return;
    _impl->state = state;
  }
  _impl->stale = false;
  if (auto *plugins = server(); plugins && _impl->held())
    plugins->onMainThread([weak = weak_from_this(), state] {
      const auto self = weak.lock();
      const auto running = self ? self->instance() : nullptr;
      const auto bytes = phBase64Decode(state);
      if (running && bytes)
        running->setState(
            {reinterpret_cast<const uint8_t *>(bytes->data()), bytes->size()});
    });
  notifyPropertyChanged("state");
}

// ── Knobs ────────────────────────────────────────────────────────────────────

PhVariant PhAudioPluginResource::values() const {
  auto values = std::make_shared<Members>();
  if (const auto running = _impl->held()) {
    const auto list = running->parameters();
    for (size_t i = 0; i < std::min(list->size(), kRows); ++i)
      values->emplace((*list)[i].name, PhVariant(running->value(i)));
  }
  return PhVariant(std::move(values));
}

void PhAudioPluginResource::setValues(const PhVariant &values) {
  const auto given = values.getAs<Members>();
  if (!given)
    return;
  for (const auto &[name, value] : *given)
    if (value.isNumeric())
      setParameter(name, value.toDouble());
}

PhVariant PhAudioPluginResource::parameters() const {
  auto rows = std::make_shared<std::vector<PhVariant>>();
  if (const auto running = _impl->held()) {
    const auto list = running->parameters();
    for (size_t i = 0; i < std::min(list->size(), kRows); ++i) {
      const PhAudioPluginParameter &each = (*list)[i];
      auto row = std::make_shared<Members>();
      row->emplace("name", PhVariant(each.name));
      row->emplace("type", PhVariant(std::string("number")));
      row->emplace("description", PhVariant(each.group));
      row->emplace("default", PhVariant(each.initial));
      row->emplace("min", PhVariant(each.least));
      row->emplace("max", PhVariant(each.most));
      rows->emplace_back(std::move(row));
    }
  }
  return PhVariant(std::move(rows));
}

std::string PhAudioPluginResource::parameterOptions() const {
  std::string text;
  if (const auto running = _impl->held())
    for (const PhAudioPluginParameter &each : *running->parameters())
      if (!each.readOnly)
        text += (text.empty() ? "" : "\n") + each.name;
  return text;
}

double PhAudioPluginResource::parameter(const std::string &name) const {
  const auto running = _impl->held();
  const auto index = running ? running->find(name) : std::nullopt;
  return index ? running->value(*index) : 0.0;
}

void PhAudioPluginResource::setParameter(const std::string &name,
                                         double value) {
  const auto running = _impl->held();
  if (const auto index = running ? running->find(name) : std::nullopt) {
    running->setValue(*index, value, true);
    PhEngine::instance().wake();
  }
}

std::string
PhAudioPluginResource::parameterText(const std::string &name) const {
  auto *plugins = server();
  const auto running = _impl->held();
  const auto index = running ? running->find(name) : std::nullopt;
  if (!index)
    return {};
  return plugins && plugins->isMainThread()
             ? running->text(*index)
             : std::format("{:.4g}", running->value(*index));
}

// ── Open ─────────────────────────────────────────────────────────────────────

std::shared_ptr<PhAudioPluginInstance> PhAudioPluginResource::instance() const {
  return _impl->held();
}

void PhAudioPluginResource::onLoad() {
  _impl->loaded = true;
  renew();
}

void PhAudioPluginResource::onUnload() {
  _impl->catchUp();
  _impl->loaded = false;
  renew();
}

void PhAudioPluginResource::renew() {
  auto *plugins = server();
  if (!plugins)
    return;
  // One that nobody holds (a value, a test) is there for this call at least.
  if (plugins->isMainThread()) {
    openHere();
    return;
  }
  plugins->onMainThread([weak = weak_from_this()] {
    if (const auto self = weak.lock())
      self->openHere();
  });
}

void PhAudioPluginResource::openHere() {
  auto *plugins = server();
  std::shared_ptr<PhAudioPluginInstance> old;
  std::string key;
  std::string saved;
  {
    std::lock_guard lock(_impl->mutex);
    old = std::exchange(_impl->instance, nullptr);
    key = _impl->plugin;
    saved = _impl->state;
    _impl->why.clear();
  }
  if (old) {
    old->news().disconnect(std::exchange(_impl->news, 0));
    old->close();
  }
  old.reset();
  if (!_impl->loaded || key.empty()) {
    plugins->changed().disconnect(std::exchange(_impl->changes, 0));
  } else {
    if (_impl->changes == 0)
      _impl->changes = plugins->changed().connect(
          [weak = weak_from_this()](const PhAudioPluginsChanged &) {
            const auto self = weak.lock();
            if (!self)
              return;
            self->notifyPropertyChanged("plugin"); // there are more to choose
            const auto running = self->instance();
            if (!running || running->isGone())
              self->openHere();
          });
    std::string why;
    std::shared_ptr<PhAudioPluginInstance> fresh;
    if (plugins->library().tookDown(key)) {
      why = "the program ended while it was last being opened";
    } else {
      const auto bytes = phBase64Decode(saved).value_or("");
      fresh = plugins->open(
          key, {reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size()},
          why);
      // It may be there all the same, and not known yet.
      if (!fresh && !plugins->library().find(key))
        plugins->look();
    }
    std::lock_guard lock(_impl->mutex);
    _impl->instance = fresh;
    _impl->why = std::move(why);
  }
  listen();
  report();
  _impl->windowOpen = false;
  notifyPropertyChanged("parameters");
  notifyPropertyChanged("values");
  notifyPropertyChanged("windowOpen");
}

void PhAudioPluginResource::listen() {
  const auto running = _impl->held();
  if (!running)
    return;
  _impl->news = running->news().connect(
      [weak = weak_from_this()](const PhAudioPluginNews &news) {
        const auto self = weak.lock();
        const auto running = self ? self->instance() : nullptr;
        if (!running)
          return;
        if (news.parameters)
          self->notifyPropertyChanged("parameters");
        if (news.values || news.parameters)
          self->notifyPropertyChanged("values");
        if (news.state) {
          self->_impl->stale = true;
          self->notifyPropertyChanged("state");
        }
        if (news.window) {
          self->_impl->windowOpen = running->isWindowOpen();
          self->notifyPropertyChanged("windowOpen");
        }
        if (news.running) {
          self->notifyPropertyChanged("latency");
          self->report();
        }
      });
}

void PhAudioPluginResource::report() {
  auto *plugins = server();
  const auto running = _impl->held();
  std::string key;
  std::string why;
  {
    std::lock_guard lock(_impl->mutex);
    key = _impl->plugin;
    why = _impl->why;
  }
  if (running && !running->isGone()) {
    const PhAudioPluginInfo &info = running->info();
    _impl->status.ok(std::format(
        "{}{}{}.", info.name, info.vendor.empty() ? "" : " by ", info.vendor));
  } else if (!plugins->hasFormats()) {
    _impl->status.warning("Turn on the VST3, CLAP or Audio Unit plugin in "
                          "Settings > Plugins.");
  } else if (key.empty()) {
    _impl->status.info("Choose the plugin to play.");
  } else if (!_impl->loaded) {
    _impl->status.report(PhDiagnostic::notInUse());
  } else if (plugins->isLooking()) {
    _impl->status.info(std::format("Looking for the plugins of this computer: "
                                   "{} left.",
                                   plugins->library().left()));
  } else if (plugins->library().tookDown(key)) {
    _impl->status.error(std::format("It is not opened: {}.", why),
                        {"openAgain"});
  } else {
    if (running)
      why = std::format("the {} plugin of Phantom Studio was turned off",
                        running->info().format);
    _impl->status.error(
        std::format("The audio plugin {} cannot be opened: {}.", key, why),
        {"findPlugins"});
  }
}

void PhAudioPluginResource::openWindow() {
  auto *plugins = server();
  if (!plugins)
    return;
  plugins->onMainThread([weak = weak_from_this()] {
    const auto self = weak.lock();
    if (!self)
      return;
    self->load();
    const auto running = self->instance();
    std::string why;
    if (running && !running->openWindow(why))
      self->_impl->status.warning(
          std::format("Its window cannot be shown: {}.", why));
  });
}

void PhAudioPluginResource::closeWindow() {
  if (auto *plugins = server())
    plugins->onMainThread([weak = weak_from_this()] {
      const auto self = weak.lock();
      if (const auto running = self ? self->instance() : nullptr)
        running->closeWindow();
    });
}

bool PhAudioPluginResource::isWindowOpen() const { return _impl->windowOpen; }

void PhAudioPluginResource::findPlugins() {
  if (auto *plugins = server())
    plugins->onMainThread([weak = weak_from_this(), plugins] {
      plugins->look(true);
      if (const auto self = weak.lock())
        self->openHere();
    });
}

void PhAudioPluginResource::openAgain() {
  if (auto *plugins = server())
    plugins->onMainThread([weak = weak_from_this(), plugins] {
      const auto self = weak.lock();
      if (!self)
        return;
      plugins->forgive(self->plugin());
      self->openHere();
    });
}

double PhAudioPluginResource::latency() const {
  const auto running = _impl->held();
  auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>();
  const int rate = audio ? audio->sampleRate() : 0;
  return running && rate > 0 ? static_cast<double>(running->latency()) / rate
                             : 0.0;
}

PhDiagnostic PhAudioPluginResource::status() const {
  return _impl->status.get();
}

PH_REGISTRATION {
  using R = PhAudioPluginResource;
  PhType<R>("AudioPluginResource")
      .module("Resource")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Media")
      .typeMeta(PhMeta::AssetIcon, "adjustments")
      .typeMeta(PhMeta::Label, "Audio Plugin")
      .typeMeta(PhMeta::Description,
                "An instrument or effect made for music programs (VST3, CLAP, "
                "Audio Unit) with all it is set to. An Audio Plugin node of a "
                "signal graph plays it.")
      .method("pluginOptions", &R::pluginOptions)
      .meta(PhMeta::ReadOnly)
      .property("plugin", &R::plugin, &R::setPlugin)
      .meta(PhMeta::OptionsMethod, "pluginOptions")
      .meta(PhMeta::Description,
            "Which of the plugins of this computer. The first time, looking "
            "for them takes a while.")
      .property("state", &R::state, &R::setState)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description, "All it is set to, as the plugin saves it.")
      .property("values", &R::values, &R::setValues)
      .meta(PhMeta::Transient)
      .meta(PhMeta::SavedAs, "state")
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::Description,
            "What its knobs are at, by their names. Setting it turns those it "
            "names.")
      .readOnlyProperty("parameters", &R::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Its knobs: a list of {name, type, description, default, min, "
            "max}.")
      .readOnlyProperty("windowOpen", &R::isWindowOpen)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("latency", &R::latency)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How much later than it goes in the sound comes out.")
      .readOnlyProperty("status", &R::status)
      .method("parameterOptions", &R::parameterOptions)
      .meta(PhMeta::ReadOnly)
      .method("parameter", &R::parameter)
      .params({"name"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description, "What a knob is at.")
      .method("setParameter", &R::setParameter)
      .params({"name", "value"})
      .meta(PhMeta::Description, "Turn a knob.")
      .method("parameterText", &R::parameterText)
      .params({"name"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "What a knob is at as the plugin writes it: \"440 Hz\".")
      .method("openWindow", &R::openWindow)
      .meta(PhMeta::AssetAction, "Open Window")
      .meta(PhMeta::Description, "The plugin's own window.")
      .method("closeWindow", &R::closeWindow)
      .method("findPlugins", &R::findPlugins)
      .meta(PhMeta::AssetAction, "Find Plugins")
      .meta(PhMeta::Description,
            "Looks for the plugins of this computer again, also into those "
            "that failed before.")
      .method("openAgain", &R::openAgain)
      .meta(PhMeta::Description,
            "Opens it though the program ended the last time it was.");
}
