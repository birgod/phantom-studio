#include "asset/PhOnlineAssetRequests.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhActivity.hpp"
#include "core/PhCallerStop.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <format>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <thread>

namespace {

constexpr int kMostListed = 60;
// Of what was found, for the calls that name it by its id.
constexpr size_t kMostKnown = 5000;
constexpr int kLongestWaitMs = 30000;
constexpr const char *kUsualSize = "2k";
// Of each of a page of assets, as somebody reads all of them.
constexpr size_t kMostTags = 12;
constexpr size_t kLongestDescription = 300;

void shorten(std::string &text) {
  if (text.size() <= kLongestDescription)
    return;
  size_t cut = kLongestDescription;
  while (cut > 0 && (text[cut] & 0xC0) == 0x80)
    --cut; // not inside a character
  text.resize(cut);
  text += "...";
}

// None for no name. Throws for one it has not.
template <typename E> std::optional<E> called(const std::string &name) {
  if (name.empty())
    return std::nullopt;
  const PhEnumInfo *names = PhTypeRegistry::findEnumInfo(&typeid(E));
  if (const auto value = names->fromString(name))
    return static_cast<E>(*value);
  std::string all;
  for (const PhEnumValueInfo &each : names->values())
    all += (all.empty() ? "" : ", ") + each.name();
  throw std::runtime_error(
      std::format("there is no '{}': there are {}", name, all));
}

std::string openProject() {
  const PhProject *project = PhEngine::instance().project();
  return project ? project->root() : std::string();
}

} // namespace

// One thing on its way. What asks the network is done on a thread of its own,
// and on the engine's what looks at the project or changes it.
class PhOnlineAssetRequests::Arriving
    : public std::enable_shared_from_this<Arriving> {
public:
  Arriving(PhAssetSourceServer &server, std::string source, PhOnlineAsset asset,
           std::string size, std::optional<double> scale)
      : _server(server), _source(std::move(source)), _asset(std::move(asset)),
        _size(std::move(size)), _scale(scale),
        _activity(std::make_unique<PhActivity>("Downloading " + _asset.name)) {}
  ~Arriving() { stop(); }

  void start() {
    run([this] { chooseSize(); });
  }
  void stop() { _stop.request_stop(); }

  // False when it is still on its way.
  bool wait(std::chrono::milliseconds longest) {
    const auto end = std::chrono::steady_clock::now() + longest;
    const std::stop_token gone = PhCallerStop::token();
    std::unique_lock lock(_mutex);
    // Now and then it is seen whether anybody still asks, and whether there is
    // an engine to do what is for its thread.
    while (!_isDone && std::chrono::steady_clock::now() < end &&
           !gone.stop_requested() &&
           PhEngine::instance().state() == PhEngineState::Running)
      _changed.wait_for(lock, std::min<std::chrono::steady_clock::duration>(
                                  end - std::chrono::steady_clock::now(),
                                  std::chrono::milliseconds(100)));
    return _isDone;
  }
  // Throws when it could not be had.
  PhOnlineAssetArrival arrival() const {
    const std::lock_guard lock(_mutex);
    if (!_error.empty())
      throw std::runtime_error(_error);
    return _arrival;
  }

private:
  template <typename Work> void run(Work work) {
    // Locked: it may have handed on to the engine's thread, which starts the
    // next one, before it is even put here.
    const std::lock_guard lock(_workerMutex);
    _worker = std::jthread([this, work = std::move(work)] {
      try {
        work();
      } catch (const std::exception &e) {
        fail(e.what());
      }
    });
  }
  // Not at all once nobody has this any more.
  template <typename Work> void onEngine(Work work) {
    PhEngine::instance().post(
        [weak = weak_from_this(), work = std::move(work)] {
          if (const auto self = weak.lock()) {
            try {
              work(*self);
            } catch (const std::exception &e) {
              self->fail(e.what());
            }
          }
        });
  }

  void chooseSize() {
    std::string error;
    const auto sizes =
        _server.variants(_source, _asset, _stop.get_token(), error);
    if (!error.empty())
      return fail(error);
    const std::string wanted = _size.empty() ? kUsualSize : _size;
    auto size = std::ranges::find(sizes, wanted, &PhOnlineAssetVariant::name);
    if (size == sizes.end() && _size.empty())
      size = sizes.begin();
    if (size == sizes.end()) {
      std::string all;
      for (const PhOnlineAssetVariant &each : sizes)
        all += (all.empty() ? "" : ", ") + each.name;
      return fail(std::format("{} is not there in '{}': there is {}",
                              _asset.name, wanted,
                              all.empty() ? "nothing" : all));
    }
    onEngine([size = *size](Arriving &self) { self.fetchUnlessThere(size); });
  }

  void fetchUnlessThere(const PhOnlineAssetVariant &size) {
    if (_stop.stop_requested())
      return fail("stopped");
    _project = openProject();
    if (_project.empty())
      return fail("no project is open");
    if (isThere(size))
      return;
    run([this, size] {
      std::string error;
      const auto download = _server.download(
          _source, _asset, size, _stop.get_token(),
          [this](int64_t received, int64_t total) {
            const std::lock_guard lock(_mutex);
            _arrival.received = received;
            _arrival.total = total;
            if (total > 0)
              _activity->setPart(static_cast<double>(received) /
                                 static_cast<double>(total));
          },
          error);
      if (!download)
        return fail(error);
      onEngine([download](Arriving &self) { self.bring(*download); });
    });
  }

  void bring(const PhOnlineAssetDownload &download) {
    if (_stop.stop_requested())
      return fail("stopped");
    // It was for the project that was open.
    if (openProject() != _project)
      return fail("the project was closed meanwhile");
    // Asked for in two ways, the other one may have been first.
    if (isThere(download.variant()))
      return;
    std::string error;
    const std::string path = _server.bring(download, error, _scale);
    if (path.empty())
      return fail(error);
    arrive(PhOnlineAssetArrivalState::Added, path, download.variant(),
           download.longestSide() *
               static_cast<float>(_scale.value_or(download.likelyScale())));
  }

  bool isThere(const PhOnlineAssetVariant &size) {
    const std::string path = _server.findBrought(_asset, size);
    if (path.empty())
      return false;
    arrive(PhOnlineAssetArrivalState::AlreadyThere, path, size, 0.0f);
    return true;
  }

  void arrive(PhOnlineAssetArrivalState state, const std::string &path,
              const PhOnlineAssetVariant &size, float longestSide) {
    const auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
    const PhAsset *asset = assets ? assets->findByPath(path) : nullptr;
    {
      const std::lock_guard lock(_mutex);
      _arrival.state = state;
      _arrival.path = PhFilePath::shorten(path);
      if (asset) {
        _arrival.assetId = asset->id;
        _arrival.typeName = asset->typeName;
      }
      _arrival.origin = _asset.origin;
      _arrival.origin.name = _asset.name;
      _arrival.origin.variant = size.name;
      _arrival.longestSide = longestSide;
    }
    end({});
  }
  void fail(const std::string &error) {
    end(error.empty() ? "it could not be had" : error);
  }
  void end(const std::string &error) {
    {
      const std::lock_guard lock(_mutex);
      _isDone = true;
      _error = error;
      _activity.reset();
    }
    _changed.notify_all();
  }

  PhAssetSourceServer &_server;
  const std::string _source;
  const PhOnlineAsset _asset;
  const std::string _size; // empty: the usual one, or the smallest
  const std::optional<double> _scale;
  std::string _project; // of the engine's thread
  std::stop_source _stop;

  mutable std::mutex _mutex;
  std::condition_variable _changed;
  std::unique_ptr<PhActivity> _activity;
  bool _isDone = false;
  PhOnlineAssetArrival _arrival;
  std::string _error;

  std::mutex _workerMutex;
  // Declared last: joined first, while what it uses is there.
  std::jthread _worker;
};

PhOnlineAssetRequests::PhOnlineAssetRequests(PhAssetSourceServer &server)
    : _server(server) {}

PhOnlineAssetRequests::~PhOnlineAssetRequests() = default;

void PhOnlineAssetRequests::stop() {
  decltype(_arriving) all;
  {
    const std::lock_guard lock(_mutex);
    all.swap(_arriving);
  }
  for (const auto &[key, arriving] : all)
    arriving->stop();
}

PhAssetSourceInfo
PhOnlineAssetRequests::sourceCalled(const std::string &name) const {
  std::string all;
  for (PhAssetSourceInfo &source : _server.sources()) {
    if (source.name == name)
      return std::move(source);
    all += (all.empty() ? "" : ", ") + source.name;
  }
  if (all.empty())
    throw std::runtime_error(
        "there is no asset site: the plugin Online Assets is to be turned on "
        "in Settings > Plugins (OnlineAssets in PluginSettings.enabled)");
  throw std::runtime_error(
      std::format("there is no site '{}': there are {}", name, all));
}

PhOnlineAsset PhOnlineAssetRequests::known(const std::string &source,
                                           const std::string &id) const {
  sourceCalled(source);
  const std::lock_guard lock(_mutex);
  const auto it = _known.find({source, id});
  if (it == _known.end())
    throw std::runtime_error(
        std::format("'{}' is not known: find() finds it first", id));
  return it->second;
}

PhOnlineAssetPage PhOnlineAssetRequests::find(const std::string &source,
                                              const std::string &words,
                                              const std::string &kind,
                                              const std::string &category,
                                              const std::string &license,
                                              const std::string &sort,
                                              int offset, int limit) {
  const PhAssetSourceInfo info = sourceCalled(source);
  PhOnlineAssetQuery query;
  query.words = words;
  query.kind = called<PhOnlineAssetKind>(kind);
  query.category = category;
  query.license = license;
  query.sort = called<PhOnlineAssetSort>(sort);
  query.offset = static_cast<size_t>(std::max(offset, 0));
  query.limit = static_cast<size_t>(std::clamp(limit, 1, kMostListed));
  if (std::ranges::any_of(info.licenses, [&](const auto &each) {
        return each.isRestricted && each.id == license;
      }))
    throw std::runtime_error(std::format(
        "what is under '{}' can only be added by a person, who agrees to that "
        "licence in the Online Assets panel",
        license));

  std::string error;
  PhOnlineAssetPage page =
      _server.search(source, query, PhCallerStop::token(), error);
  if (!error.empty())
    throw std::runtime_error(error);
  if (page.next == 0) {
    const size_t after = query.offset + page.assets.size();
    page.next = !page.assets.empty() && after < page.total ? after : 0;
  }
  // From a source that does not listen.
  std::erase_if(page.assets, [](const PhOnlineAsset &asset) {
    return asset.origin.isRestricted();
  });
  const std::lock_guard lock(_mutex);
  if (_known.size() > kMostKnown)
    _known.clear();
  for (PhOnlineAsset &asset : page.assets) {
    _known.insert_or_assign({source, asset.id}, asset);
    shorten(asset.description);
    asset.tags.resize(std::min(asset.tags.size(), kMostTags));
  }
  return page;
}

std::vector<PhOnlineAssetCategory>
PhOnlineAssetRequests::categoriesOf(const std::string &source,
                                    const std::string &kind) {
  sourceCalled(source);
  std::string error;
  auto all = _server.categories(source, called<PhOnlineAssetKind>(kind),
                                PhCallerStop::token(), error);
  if (!error.empty())
    throw std::runtime_error(error);
  return all;
}

std::vector<PhOnlineAssetVariant>
PhOnlineAssetRequests::sizesOf(const std::string &source,
                               const std::string &id) {
  std::string error;
  auto all =
      _server.variants(source, known(source, id), PhCallerStop::token(), error);
  if (!error.empty())
    throw std::runtime_error(error);
  return all;
}

PhOnlineAssetArrival PhOnlineAssetRequests::add(const std::string &source,
                                                const std::string &id,
                                                const std::string &size,
                                                double scale, int waitMs) {
  if (!(scale >= 0.0))
    throw std::runtime_error("a scale is more than 0");
  const PhOnlineAsset asset = known(source, id);
  const std::pair key(Key(source, id), size);
  std::shared_ptr<Arriving> arriving;
  {
    const std::lock_guard lock(_mutex);
    auto &there = _arriving[key];
    if (!there) {
      there = std::make_shared<Arriving>(_server, source, asset, size,
                                         scale > 0.0 ? std::optional(scale)
                                                     : std::nullopt);
      there->start();
    }
    arriving = there;
  }
  if (arriving->wait(
          std::chrono::milliseconds(std::clamp(waitMs, 0, kLongestWaitMs)))) {
    // Told now: asked for again, it is looked for in the project.
    const std::lock_guard lock(_mutex);
    if (const auto it = _arriving.find(key);
        it != _arriving.end() && it->second == arriving)
      _arriving.erase(it);
  }
  return arriving->arrival();
}

bool PhOnlineAssetRequests::stopAdding(const std::string &source,
                                       const std::string &id) {
  // Let go after the lock: they are waited for.
  std::vector<std::shared_ptr<Arriving>> stopped;
  const std::lock_guard lock(_mutex);
  for (auto it = _arriving.begin(); it != _arriving.end();) {
    if (it->first.first != Key(source, id)) {
      ++it;
      continue;
    }
    it->second->stop();
    stopped.push_back(std::move(it->second));
    it = _arriving.erase(it);
  }
  return !stopped.empty();
}
