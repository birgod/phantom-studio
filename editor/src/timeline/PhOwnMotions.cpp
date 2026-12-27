#include "timeline/PhOwnMotions.hpp"

#include "timeline/PhMotionPresets.hpp"
#include <core/PhString.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <serialization/PhArchiveFile.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace PhOwnMotions {

namespace {

constexpr const char *kName = "name";
constexpr const char *kMotion = "motion";
constexpr const char *kExtension = ".motion";

fs::path folder() { return PhFilePath::userRoot() / "motions"; }

// What a file may be called on every system.
std::string fileName(const std::string &name) {
  std::string out;
  for (const char c : PhString::trim(name))
    out += std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos ||
                   static_cast<unsigned char>(c) < 32
               ? '_'
               : c;
  while (!out.empty() && (out.back() == '.' || out.back() == ' '))
    out.pop_back();
  return out;
}

fs::path fileOf(const std::string &name) {
  return folder() / PhFilePath::fromUtf8(fileName(name) + kExtension);
}

// Whether it is a file here, and nothing elsewhere that somebody names.
bool isHere(const fs::path &file) {
  std::error_code none;
  return file.extension() == kExtension &&
         file.parent_path().lexically_normal() == folder().lexically_normal() &&
         fs::is_regular_file(file, none);
}

// Each property of copied keys.
template <typename F> void eachOf(PhTimeline &copied, F &&f) {
  auto tracks = copied.tracks();
  for (PhTimelineTrack &track : tracks)
    for (PhTimelineClip &clip : track.clips) {
      auto properties = clip.animation.tracks();
      std::erase_if(properties,
                    [&](PhAnimationTrack &property) { return !f(property); });
      clip.animation.setTracks(std::move(properties));
    }
  copied.setTracks(std::move(tracks));
}

// The number of keys, and whether those are of what the property is by itself
// and of no motion that is known.
bool isOpen(const PhAnimationTrack &property) {
  return property.replaced().empty() && PhMotionPresets::isByRest(property) &&
         property.endTime() > 1e-3 + (property.channels().empty()
                                          ? 0.0
                                          : property.channels()[0].startTime());
}

} // namespace

std::optional<PhTimeline> made(const PhTimeline &timeline,
                               const PhKeyEdits::Keys &keys, bool comesTo) {
  PhTimeline motion = PhKeyEdits::copy(timeline, keys);
  eachOf(motion, [&](PhAnimationTrack &property) {
    if (!property.replaced().empty() || !PhMotionPresets::isByRest(property))
      return true;
    // A single key says how the thing is by itself, as it is anyway.
    return PhMotionPresets::makeOwn(property, comesTo);
  });
  auto tracks = motion.tracks();
  std::erase_if(tracks, [](const PhTimelineTrack &track) {
    return std::ranges::all_of(track.clips, [](const PhTimelineClip &clip) {
      return clip.animation.tracks().empty();
    });
  });
  // Of whatever it is put on.
  for (PhTimelineTrack &track : tracks) {
    track.name.clear();
    track.target.clear();
  }
  if (tracks.empty())
    return std::nullopt;
  motion.setTracks(std::move(tracks));
  return motion;
}

bool hasSides(const PhTimeline &timeline, const PhKeyEdits::Keys &keys) {
  PhTimeline copied = PhKeyEdits::copy(timeline, keys);
  bool any = false;
  eachOf(copied, [&](const PhAnimationTrack &property) {
    any = any || isOpen(property);
    return true;
  });
  return any;
}

bool comesTo(const PhTimeline &timeline, const PhKeyEdits::Keys &keys,
             const PhMotionPresets::Subject &subject) {
  PhTimeline copied = PhKeyEdits::copy(timeline, keys);
  int sides = 0;
  eachOf(copied, [&](const PhAnimationTrack &property) {
    if (!isOpen(property)) {
      // One that is known says it for all.
      for (const PhReplacedKeys &what : property.replaced())
        if (const auto *preset = PhMotionPresets::find(what.by))
          sides += preset->kind == PhMotionPresets::Kind::In    ? 1
                   : preset->kind == PhMotionPresets::Kind::Out ? -1
                                                                : 0;
      return true;
    }
    for (const auto *value : {&subject.opacity, &subject.position,
                              &subject.scale, &subject.rotation}) {
      if (!*value || (*value)->path != property.path())
        continue;
      const auto &own =
          (*value)->own.empty() ? (*value)->numbers : (*value)->own;
      if (own.size() != property.channels().size())
        continue;
      const auto isAt = [&](double time) {
        for (size_t c = 0; c < own.size(); ++c)
          if (std::abs(property.channels()[c].evaluate(time) - own[c]) >
              1e-3 * std::max(1.0, std::abs(own[c])))
            return false;
        return true;
      };
      sides += static_cast<int>(isAt(property.endTime())) -
               static_cast<int>(isAt(0.0));
    }
    return true;
  });
  return sides > 0;
}

std::vector<Saved> all() {
  std::vector<Saved> found;
  std::error_code none;
  for (fs::directory_iterator it(folder(), none), end; !none && it != end;
       it.increment(none)) {
    if (!isHere(it->path()))
      continue;
    const std::string id = PhFilePath::toUtf8(it->path());
    const auto document = PhArchiveFile::read(id, PhArchive::Format::TOML);
    if (document && document->isObject() && document->find(kMotion))
      found.push_back(
          {id, document->value(kName, PhFilePath::toUtf8(it->path().stem()))});
  }
  std::ranges::sort(found, [](const Saved &a, const Saved &b) {
    const std::string one = PhString::toLower(a.name),
                      other = PhString::toLower(b.name);
    return std::tie(one, a.id) < std::tie(other, b.id);
  });
  return found;
}

bool has(const std::string &name) {
  return !fileName(name).empty() && isHere(fileOf(name));
}

std::optional<PhTimeline> read(const std::string &id) {
  if (!isHere(PhFilePath::fromUtf8(id)))
    return std::nullopt;
  const auto document = PhArchiveFile::read(id, PhArchive::Format::TOML);
  const PhArchive *keys =
      document && document->isObject() ? document->find(kMotion) : nullptr;
  PhTimeline motion;
  if (!keys || !keys->isObject() ||
      !PhReflectionArchive::load(&motion, PhTypeRegistry::getType<PhTimeline>(),
                                 *keys) ||
      motion.tracks().empty())
    return std::nullopt;
  return motion;
}

std::string save(const PhTimeline &motion, const std::string &name,
                 std::string &error) {
  if (fileName(name).empty()) {
    error = "A motion needs a name";
    return {};
  }
  const fs::path file = fileOf(name);
  const std::string id = PhFilePath::toUtf8(file);
  std::error_code failed;
  fs::create_directories(folder(), failed);
  if (fs::exists(file, failed) && !PhFile::moveToTrash(id)) {
    error = "The motion " + name + " there is could not be moved to the trash";
    return {};
  }
  PhTimeline value = motion;
  PhArchive document = PhArchive::object();
  document[kName] = PhString::trim(name);
  document[kMotion] =
      PhReflectionArchive::save(&value, PhTypeRegistry::getType<PhTimeline>());
  if (!PhArchiveFile::write(id, std::move(document), PhArchive::Format::TOML)) {
    error = id + " could not be written";
    return {};
  }
  return id;
}

bool remove(const std::string &id) {
  return isHere(PhFilePath::fromUtf8(id)) && PhFile::moveToTrash(id);
}

} // namespace PhOwnMotions
