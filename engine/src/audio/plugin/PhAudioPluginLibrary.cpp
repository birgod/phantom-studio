#include "audio/plugin/PhAudioPluginLibrary.hpp"

#include "audio/plugin/PhAudioPluginLooker.hpp"
#include "core/PhLog.hpp"
#include "os/PhAtomicFile.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <system_error>
#include <utility>

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

constexpr int kVersion = 1;
constexpr const char *kOpening = "opening ";

struct Seen {
  std::string stamp;
  bool refused = false; // it did not survive it
  std::vector<PhAudioPluginInfo> plugins;
};
// By format, then by path.
using Places = std::map<std::string, std::map<std::string, Seen>>;

std::string textOf(const fs::path &path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), {}};
}

Places read(const fs::path &file) {
  Places places;
  const Json json = Json::parse(textOf(file), nullptr, false);
  if (!json.is_object() || json.value("version", 0) != kVersion)
    return places;
  try {
    for (const auto &[format, paths] : json.at("formats").items())
      for (const auto &[path, entry] : paths.items()) {
        Seen seen;
        seen.stamp = entry.at("stamp").get<std::string>();
        seen.refused = entry.value("refused", false);
        for (const Json &plugin : entry.at("plugins"))
          seen.plugins.push_back(
              {format, plugin.at("id").get<std::string>(), path,
               plugin.value("name", ""), plugin.value("vendor", ""),
               plugin.value("version", ""), plugin.value("instrument", false)});
        places[format][path] = std::move(seen);
      }
  } catch (const Json::exception &) {
    return {}; // looked for anew
  }
  return places;
}

std::string written(const Places &places) {
  Json formats = Json::object();
  for (const auto &[format, paths] : places)
    for (const auto &[path, seen] : paths) {
      Json plugins = Json::array();
      for (const PhAudioPluginInfo &info : seen.plugins)
        plugins.push_back({{"id", info.id},
                           {"name", info.name},
                           {"vendor", info.vendor},
                           {"version", info.version},
                           {"instrument", info.instrument}});
      formats[format][path] = {{"stamp", seen.stamp},
                               {"refused", seen.refused},
                               {"plugins", std::move(plugins)}};
    }
  // A plugin may call itself anything, in whatever letters.
  return Json{{"version", kVersion}, {"formats", std::move(formats)}}.dump(
      1, ' ', false, Json::error_handler_t::replace);
}

} // namespace

struct PhAudioPluginLibrary::Impl {
  fs::path file;
  fs::path mark;
  Elsewhere elsewhere;

  mutable std::mutex mutex;
  Places places;
  std::set<std::string> down; // keys of plugins that were being opened

  struct Next {
    std::shared_ptr<PhAudioPluginFormat> format;
    PhAudioPluginCandidate candidate;
  };
  std::deque<Next> next;
  std::optional<Next> now;                     // that `looker` is at
  std::unique_ptr<PhAudioPluginLooker> looker; // of the last format
  std::string lookerOf;
  bool changed = false;

  // Whoever looks into those of `format`, or null.
  PhAudioPluginLooker *lookerFor(const PhAudioPluginFormat &format) {
    if (lookerOf != format.name()) {
      looker = elsewhere ? elsewhere(format) : nullptr;
      lookerOf = format.name();
    }
    return looker && !looker->isUnable() ? looker.get() : nullptr;
  }
  void letGo() {
    now.reset();
    looker.reset();
    lookerOf.clear();
  }

  std::vector<PhAudioPluginInfo> lookHere(const PhAudioPluginLibrary &library,
                                          const Next &one) const {
    const Mark mark(library, one.format->name() + "\n" + one.candidate.path +
                                 "\n" + one.candidate.stamp);
    try {
      return one.format->look(one.candidate.path);
    } catch (const std::exception &error) {
      PH_LOG_WARN("Audio plugins: {}: {}", one.candidate.path, error.what());
    }
    return {};
  }
  void keep(const Next &one, Seen seen) {
    seen.stamp = one.candidate.stamp;
    for (PhAudioPluginInfo &info : seen.plugins) {
      info.format = one.format->name();
      info.path = one.candidate.path;
    }
    {
      std::lock_guard lock(mutex);
      places[one.format->name()][one.candidate.path] = std::move(seen);
    }
    changed = true;
    if (next.empty()) {
      save();
      letGo();
    }
  }

  void save() {
    std::string text;
    {
      std::lock_guard lock(mutex);
      text = written(places);
    }
    phWriteFileAtomically(PhFilePath::toUtf8(file), text);
    changed = false;
  }
};

PhAudioPluginLibrary::PhAudioPluginLibrary(fs::path folder, Elsewhere elsewhere)
    : _impl(std::make_unique<Impl>()) {
  _impl->elsewhere = std::move(elsewhere);
  std::error_code error;
  fs::create_directories(folder, error);
  _impl->file = folder / "audio-plugins.json";
  _impl->mark = folder / "audio-plugins.running";
  _impl->places = read(_impl->file);

  // The program went down in the middle of one.
  if (fs::exists(_impl->mark, error)) {
    const std::string what = textOf(_impl->mark);
    fs::remove(_impl->mark, error);
    if (what.starts_with(kOpening)) {
      _impl->down.insert(what.substr(std::string_view(kOpening).size()));
    } else if (const size_t line = what.find('\n'), last = what.rfind('\n');
               line != std::string::npos && last != line) {
      Seen seen;
      seen.stamp = what.substr(last + 1);
      seen.refused = true;
      _impl->places[what.substr(0, line)]
                   [what.substr(line + 1, last - line - 1)] = std::move(seen);
      _impl->save();
    }
    PH_LOG_WARN("Audio plugins: the program did not survive {}", what);
  }
}

PhAudioPluginLibrary::~PhAudioPluginLibrary() {
  if (_impl->changed)
    _impl->save();
}

std::vector<PhAudioPluginInfo> PhAudioPluginLibrary::all() const {
  std::vector<PhAudioPluginInfo> found;
  {
    std::lock_guard lock(_impl->mutex);
    for (const auto &[format, paths] : _impl->places)
      for (const auto &[path, seen] : paths)
        for (const PhAudioPluginInfo &info : seen.plugins)
          // One that is there twice (for this user and for all) is the first.
          if (std::ranges::none_of(found, [&](const PhAudioPluginInfo &each) {
                return each.format == info.format && each.id == info.id;
              }))
            found.push_back(info);
  }
  std::ranges::stable_sort(found, {}, &PhAudioPluginInfo::name);
  return found;
}

std::optional<PhAudioPluginInfo>
PhAudioPluginLibrary::find(const std::string &key) const {
  std::lock_guard lock(_impl->mutex);
  for (const auto &[format, paths] : _impl->places) {
    if (!key.starts_with(format + ":"))
      continue;
    for (const auto &[path, seen] : paths)
      for (const PhAudioPluginInfo &info : seen.plugins)
        if (info.key() == key)
          return info;
  }
  return std::nullopt;
}

std::vector<std::string> PhAudioPluginLibrary::refused() const {
  std::vector<std::string> found;
  std::lock_guard lock(_impl->mutex);
  for (const auto &[format, paths] : _impl->places)
    for (const auto &[path, seen] : paths)
      if (seen.refused)
        found.push_back(path);
  return found;
}

void PhAudioPluginLibrary::look(
    std::vector<std::shared_ptr<PhAudioPluginFormat>> formats, bool again) {
  _impl->next.clear();
  _impl->letGo(); // what it was at is among them again
  for (const auto &format : formats) {
    const auto candidates = format->candidates();
    std::lock_guard lock(_impl->mutex);
    auto &paths = _impl->places[format->name()];
    // What is no longer there.
    std::erase_if(paths, [&](const auto &entry) {
      const bool there = std::ranges::any_of(candidates, [&](const auto &each) {
        return each.path == entry.first;
      });
      _impl->changed |= !there;
      return !there;
    });
    for (const PhAudioPluginCandidate &candidate : candidates) {
      const auto known = paths.find(candidate.path);
      if (known == paths.end() || known->second.stamp != candidate.stamp ||
          (again && known->second.refused))
        _impl->next.push_back({format, candidate});
    }
  }
}

bool PhAudioPluginLibrary::step() {
  if (!_impl->now) {
    if (_impl->next.empty()) {
      if (_impl->changed)
        _impl->save();
      return false;
    }
    _impl->now = std::move(_impl->next.front());
    _impl->next.pop_front();
    if (auto *looker = _impl->lookerFor(*_impl->now->format))
      looker->look(_impl->now->candidate.path);
  }

  Seen seen;
  if (auto *looker = _impl->lookerFor(*_impl->now->format)) {
    auto found = looker->poll();
    if (!found && !looker->isUnable())
      return false;
    if (found) {
      seen.refused = !found->survived;
      seen.plugins = std::move(found->plugins);
      if (seen.refused)
        PH_LOG_WARN("Audio plugins: {} is let be: {}",
                    _impl->now->candidate.path, found->why);
      const Impl::Next one = std::move(*std::exchange(_impl->now, {}));
      _impl->keep(one, std::move(seen));
      return true;
    }
  }
  const Impl::Next one = std::move(*std::exchange(_impl->now, {}));
  seen.plugins = _impl->lookHere(*this, one);
  _impl->keep(one, std::move(seen));
  return true;
}

bool PhAudioPluginLibrary::isLooking() const { return left() > 0; }
size_t PhAudioPluginLibrary::left() const {
  return _impl->next.size() + (_impl->now ? 1 : 0);
}

void PhAudioPluginLibrary::drop(const std::string &format) {
  std::erase_if(_impl->next, [&](const Impl::Next &next) {
    return next.format->name() == format;
  });
  if (_impl->lookerOf == format)
    _impl->letGo();
}

PhAudioPluginLibrary::Mark::Mark(const PhAudioPluginLibrary &library,
                                 const std::string &what)
    : _file(library._impl->mark) {
  std::ofstream(_file, std::ios::binary) << what;
}

PhAudioPluginLibrary::Mark::~Mark() {
  std::error_code error;
  fs::remove(_file, error);
}

bool PhAudioPluginLibrary::tookDown(const std::string &key) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->down.contains(key);
}
void PhAudioPluginLibrary::forgive(const std::string &key) {
  std::lock_guard lock(_impl->mutex);
  _impl->down.erase(key);
}
