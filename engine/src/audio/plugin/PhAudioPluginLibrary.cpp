#include "audio/plugin/PhAudioPluginLibrary.hpp"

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

  mutable std::mutex mutex;
  Places places;
  std::set<std::string> down; // keys of plugins that were being opened

  struct Next {
    std::shared_ptr<PhAudioPluginFormat> format;
    PhAudioPluginCandidate candidate;
  };
  std::deque<Next> next;
  bool changed = false;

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

PhAudioPluginLibrary::PhAudioPluginLibrary(fs::path folder)
    : _impl(std::make_unique<Impl>()) {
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
  if (_impl->next.empty()) {
    if (_impl->changed)
      _impl->save();
    return false;
  }
  const Impl::Next next = std::move(_impl->next.front());
  _impl->next.pop_front();
  Seen seen;
  seen.stamp = next.candidate.stamp;
  {
    const Mark mark(*this, next.format->name() + "\n" + next.candidate.path +
                               "\n" + next.candidate.stamp);
    try {
      seen.plugins = next.format->look(next.candidate.path);
    } catch (const std::exception &error) {
      PH_LOG_WARN("Audio plugins: {}: {}", next.candidate.path, error.what());
    }
  }
  for (PhAudioPluginInfo &info : seen.plugins) {
    info.format = next.format->name();
    info.path = next.candidate.path;
  }
  {
    std::lock_guard lock(_impl->mutex);
    _impl->places[next.format->name()][next.candidate.path] = std::move(seen);
  }
  _impl->changed = true;
  if (_impl->next.empty())
    _impl->save();
  return true;
}

bool PhAudioPluginLibrary::isLooking() const { return !_impl->next.empty(); }
size_t PhAudioPluginLibrary::left() const { return _impl->next.size(); }

void PhAudioPluginLibrary::drop(const std::string &format) {
  std::erase_if(_impl->next, [&](const Impl::Next &next) {
    return next.format->name() == format;
  });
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
