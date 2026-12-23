#include "audio/plugin/PhAudioPluginServer.hpp"

#include "PhEngine.hpp"
#include "audio/plugin/PhAudioPluginLooker.hpp"
#include "core/PhLog.hpp"
#include "core/PhProviderServer.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhPluginServer.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <format>
#include <thread>
#include <utility>
#include <vector>

struct PhAudioPluginServer::Impl {
  std::thread::id mainThread;
  std::unique_ptr<PhAudioPluginLibrary> library;
  std::vector<std::shared_ptr<PhAudioPluginInstance>> instances;
  std::vector<std::string> formats; // as they were in the last update
  PhSignal<PhProviderRemovedEvent>::ConnectionId removing = 0;
  PhSignal<PhAudioPluginsChanged> changed;
  bool looked = false;

  static PhProviderServer *providers() {
    return PhEngine::instance().findSubsystem<PhProviderServer>();
  }
  static std::vector<std::shared_ptr<PhAudioPluginFormat>> all() {
    auto *server = providers();
    return server ? server->all<PhAudioPluginFormat>()
                  : std::vector<std::shared_ptr<PhAudioPluginFormat>>{};
  }

  // For a format one of our plugins brings: another process can load that too.
  static std::unique_ptr<PhAudioPluginLooker>
  elsewhere(const PhAudioPluginFormat &format) {
    const auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>();
    const auto *server = providers();
    if (!format.runsThemToLook() || !plugins || !server)
      return nullptr;
    const std::string owner = server->getOwner(
        std::string(PhAudioPluginFormat::kKind), format.name());
    const std::string bundle =
        owner.empty() ? std::string() : plugins->bundleDir(owner);
    if (bundle.empty())
      return nullptr;
    return std::make_unique<PhAudioPluginLooker>(
        format.name(), bundle, PhFilePath::resolve("cache://audio-plugins"));
  }

  // Its code is about to go, and with it what it made.
  void drop(const std::string &format) {
    library->drop(format);
    for (const auto &instance : instances)
      if (instance->info().format == format)
        instance->close();
  }
};

PhAudioPluginServer::PhAudioPluginServer() : _impl(std::make_unique<Impl>()) {}
PhAudioPluginServer::~PhAudioPluginServer() = default;

bool PhAudioPluginServer::initialize() {
  _impl->mainThread = std::this_thread::get_id();
  _impl->library = std::make_unique<PhAudioPluginLibrary>(
      PhFilePath::localRoot(), Impl::elsewhere);
  if (auto *providers = Impl::providers())
    _impl->removing = providers->removed().connect(
        [this](const PhProviderRemovedEvent &gone) {
          if (gone.kind == PhAudioPluginFormat::kKind)
            _impl->drop(gone.name);
        });
  return true;
}

void PhAudioPluginServer::finalize() {
  if (auto *providers = Impl::providers())
    providers->removed().disconnect(_impl->removing);
  _impl->removing = 0;
  for (const auto &instance : _impl->instances)
    instance->close();
  _impl->instances.clear();
  _impl->library.reset();
}

void PhAudioPluginServer::update() {
  if (!_impl->library)
    return;
  bool changed = false;
  std::vector<std::string> formats;
  if (auto *providers = Impl::providers())
    formats = providers->getNames(std::string(PhAudioPluginFormat::kKind));
  if (formats != _impl->formats) {
    _impl->formats = std::move(formats);
    changed = true;
    if (_impl->looked)
      _impl->library->look(Impl::all(), false);
  }
  // One at a time: the rest of the program goes on in between.
  if (_impl->library->isLooking())
    changed |= _impl->library->step();

  // Closed here, whichever thread let go of it last.
  std::erase_if(_impl->instances,
                [](const auto &instance) { return instance.use_count() == 1; });
  // One may be opened as another tells its news.
  const auto instances = _impl->instances;
  for (const auto &instance : instances)
    instance->update();
  // Once more for a voice; one at a time, as well.
  const auto wanting =
      std::ranges::find_if(instances, &PhAudioPluginInstance::wantsVoice);
  if (wanting != instances.end()) {
    PhAudioPluginInstance &first = **wanting;
    std::string why;
    auto voice = open(first.info().key(), first.state(), why);
    if (!voice)
      PH_LOG_WARN("Audio plugins: {} cannot be opened for another voice: {}",
                  first.info().name, why);
    first.addVoice(std::move(voice));
  }
  if (changed)
    _impl->changed.notify({});
}

bool PhAudioPluginServer::isBusy() const {
  return _impl->library &&
         (_impl->library->isLooking() ||
          std::ranges::any_of(_impl->instances, [](const auto &instance) {
            return instance->isWindowOpen() || instance->wantsVoice();
          }));
}

bool PhAudioPluginServer::isMainThread() const {
  return std::this_thread::get_id() == _impl->mainThread;
}

void PhAudioPluginServer::onMainThread(std::function<void()> task) {
  if (isMainThread())
    task();
  else
    PhEngine::instance().post(std::move(task));
}

bool PhAudioPluginServer::hasFormats() const {
  auto *providers = Impl::providers();
  return providers &&
         !providers->getNames(std::string(PhAudioPluginFormat::kKind)).empty();
}
bool PhAudioPluginServer::hasFormat(const std::string &name) const {
  auto *providers = Impl::providers();
  return providers && providers->find<PhAudioPluginFormat>(name) != nullptr;
}

const PhAudioPluginLibrary &PhAudioPluginServer::library() const {
  return *_impl->library;
}

void PhAudioPluginServer::look(bool anew) {
  if (_impl->looked && !anew)
    return;
  _impl->looked = true;
  _impl->library->look(Impl::all(), anew);
  if (_impl->library->isLooking())
    PH_LOG_INFO("Audio plugins: looking into {}", _impl->library->left());
  PhEngine::instance().wake();
}

bool PhAudioPluginServer::isLooking() const {
  return _impl->library->isLooking();
}

void PhAudioPluginServer::forgive(const std::string &key) {
  _impl->library->forgive(key);
}

std::shared_ptr<PhAudioPluginInstance>
PhAudioPluginServer::open(const std::string &key,
                          std::span<const uint8_t> state, std::string &why) {
  const auto info = _impl->library->find(key);
  if (!info) {
    why = "it is not installed on this computer";
    // Or it is, and is one of these.
    std::string refused;
    for (const std::string &path : _impl->library->refused())
      refused += (refused.empty() ? "" : ", ") +
                 PhFilePath::toUtf8(PhFilePath::fromUtf8(path).filename());
    if (!refused.empty())
      why +=
          std::format(", or did not let itself be looked into ({})", refused);
    return nullptr;
  }
  auto *providers = Impl::providers();
  const auto format =
      providers ? providers->find<PhAudioPluginFormat>(info->format) : nullptr;
  if (!format) {
    why =
        std::format("the {} plugin of Phantom Studio is not on", info->format);
    return nullptr;
  }
  auto instance = std::make_shared<PhAudioPluginInstance>(*info);
  try {
    const PhAudioPluginLibrary::Mark mark(*_impl->library, "opening " + key);
    if (!instance->open(*format, why))
      return nullptr;
    if (!state.empty() && !instance->setState(state))
      PH_LOG_WARN("Audio plugins: {} did not take back what was saved of it",
                  info->name);
  } catch (const std::exception &error) {
    why = error.what();
    return nullptr;
  }
  _impl->instances.push_back(instance);
  return instance;
}

PhSignal<PhAudioPluginsChanged> &PhAudioPluginServer::changed() {
  return _impl->changed;
}

PH_REGISTRATION {
  PhType<PhAudioPluginServer>("AudioPluginServer")
      .module("Audio")
      .base<PhSubsystem>();
}
