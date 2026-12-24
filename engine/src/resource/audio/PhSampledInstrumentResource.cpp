#include "resource/audio/PhSampledInstrumentResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "audio/PhSfz.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhSnapshot.hpp"
#include "core/PhString.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioClipResource.hpp"

#include <cstring>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace {

// Of recordings, as they are in memory: a set of a grand piano may be many
// times this, and is for players that read as they play.
constexpr size_t kMostBytes = size_t{4} << 30;

// What a recording says of itself, in the "smpl" part of a WAV.
struct OwnLoop {
  std::optional<int> rootKey;
  int64_t start = 0;
  int64_t end = 0; // the frame after its last; 0 for no loop
};

OwnLoop ownLoop(const std::string &path) {
  OwnLoop own;
  PhFile file(path);
  uint8_t head[12];
  if (!file.open(PhFile::ReadOnly) || file.read(head, 12) != 12 ||
      std::memcmp(head, "RIFF", 4) != 0 || std::memcmp(head + 8, "WAVE", 4))
    return own;
  const auto number = [](const uint8_t *at) {
    return static_cast<uint32_t>(at[0]) | static_cast<uint32_t>(at[1]) << 8 |
           static_cast<uint32_t>(at[2]) << 16 |
           static_cast<uint32_t>(at[3]) << 24;
  };
  uint64_t at = 12;
  for (int parts = 0; parts < 1000; ++parts) {
    uint8_t name[8];
    if (!file.seek(at) || file.read(name, 8) != 8)
      return own;
    const uint32_t size = number(name + 4);
    if (std::memcmp(name, "smpl", 4) == 0) {
      uint8_t said[60];
      const size_t had = file.read(said, sizeof said);
      if (had >= 36 && size >= 36) {
        const uint32_t key = number(said + 12);
        if (key > 0 && key < 128) // 0 is what is written by those who know none
          own.rootKey = static_cast<int>(key);
        if (had >= 60 && size >= 60 && number(said + 28) > 0) {
          own.start = number(said + 36 + 8);
          own.end = static_cast<int64_t>(number(said + 36 + 12)) + 1;
          if (own.end <= own.start + 1)
            own.start = own.end = 0;
        }
      }
      return own;
    }
    at += 8 + static_cast<uint64_t>(size) + (size & 1);
  }
  return own;
}

} // namespace

struct PhSampledInstrumentResource::Impl {
  mutable std::mutex mutex; // it is read on another thread
  std::string sourcePath;
  PhDiagnostic status;
  PhSnapshot<PhSampleMap> map;

  std::shared_ptr<const PhSampleMap> read(const std::string &path,
                                          PhDiagnostic &told) const;
};

PhSampledInstrumentResource::PhSampledInstrumentResource()
    : _impl(std::make_unique<Impl>()) {}
PhSampledInstrumentResource::~PhSampledInstrumentResource() = default;

std::string PhSampledInstrumentResource::sourcePath() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->sourcePath;
}
void PhSampledInstrumentResource::setSourcePath(const std::string &path) {
  const std::string shortened = PhFilePath::shorten(path);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->sourcePath == shortened)
      return;
    _impl->sourcePath = shortened;
  }
  edited();
}
bool PhSampledInstrumentResource::loadSource(const std::string &path) {
  setSourcePath(path);
  return true;
}

size_t PhSampledInstrumentResource::contentBytes() const {
  const auto held = map();
  return held ? held->bytes() : 0;
}
bool PhSampledInstrumentResource::canReleaseContent() const {
  return !sourcePath().empty();
}

std::shared_ptr<const PhSampleMap> PhSampledInstrumentResource::map() const {
  return _impl->map.get();
}
int PhSampledInstrumentResource::zoneCount() const {
  const auto held = map();
  return held ? static_cast<int>(held->zones.size()) : 0;
}
PhDiagnostic PhSampledInstrumentResource::status() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

std::shared_ptr<const PhSampleMap>
PhSampledInstrumentResource::Impl::read(const std::string &path,
                                        PhDiagnostic &told) const {
  const auto textOf =
      [](const std::string &from) -> std::optional<std::string> {
    PhFile file(from);
    if (!file.open(PhFile::ReadOnly))
      return std::nullopt;
    return file.readAll();
  };
  const auto text = textOf(path);
  if (!text) {
    told = PhDiagnostic::error("The .sfz file cannot be opened.");
    return nullptr;
  }
  const std::filesystem::path folder = PhFilePath::resolve(path).parent_path();
  const auto beside = [&](const std::string &name) {
    return PhFilePath::toUtf8(folder / PhFilePath::fromUtf8(name));
  };
  PhSfz sfz = PhSfz::read(
      *text, [&](const std::string &name) { return textOf(beside(name)); });

  struct Recording {
    std::shared_ptr<const PhAudioClip> clip;
    OwnLoop own;
  };
  std::map<std::string, Recording> recordings;
  size_t bytes = 0;
  int missing = 0;
  int tooMuch = 0;
  std::string firstMissing;
  auto map = std::make_shared<PhSampleMap>();
  map->switchKey = sfz.switchKey;
  map->controls = sfz.controls;
  for (PhSfzRegion &region : sfz.regions) {
    PhSampleZone &zone = region.zone;
    if (!region.sample.empty()) {
      auto at = recordings.find(region.sample);
      if (at == recordings.end()) {
        Recording recording;
        const std::string file = beside(region.sample);
        if (bytes >= kMostBytes) {
          ++tooMuch;
        } else if ((recording.clip = PhAudioClipResource::read(file, 0, 0))) {
          recording.own = ownLoop(file);
          bytes += recording.clip->samples()->size() * sizeof(float);
        } else {
          if (missing++ == 0)
            firstMissing = region.sample;
        }
        at = recordings.emplace(region.sample, std::move(recording)).first;
      }
      const OwnLoop &own = at->second.own;
      zone.clip = at->second.clip;
      if (!region.isRootSaid && own.rootKey)
        zone.rootKey = *own.rootKey;
      if (!region.isLoopSaid && own.end > 0) {
        zone.loopStart = own.start;
        zone.loopEnd = own.end;
      }
      // One with a loop is there to be looped.
      if (!region.isPlaySaid && own.end > 0)
        zone.play = PhSamplePlay::Loop;
    }
    map->zones.push_back(std::move(zone));
  }

  if (map->zones.empty())
    told = PhDiagnostic::error(
        sfz.why.empty()
            ? std::string("There is nothing in it that a key plays.")
            : std::format("Nothing in it can be played: {}.", sfz.why));
  else if (missing > 0)
    told = PhDiagnostic::warning(
        std::format("{} of its recordings cannot be read, \"{}\" the first.",
                    missing, firstMissing));
  else if (tooMuch > 0)
    told = PhDiagnostic::warning(std::format(
        "It is too large: {} of its recordings are left out.", tooMuch));
  else if (!sfz.why.empty())
    told = PhDiagnostic::warning(
        std::format("Not all of it can be read: {}.", sfz.why));
  else
    told = PhDiagnostic::ok(
        sfz.leftOut > 0
            ? std::format("{} recordings, {} MB. {} parts are left out: sounds "
                          "of keys let go of, of knobs, or made without a "
                          "recording.",
                          recordings.size(), bytes >> 20, sfz.leftOut)
            : std::format("{} recordings, {} MB.", recordings.size(),
                          bytes >> 20));
  return map;
}

void PhSampledInstrumentResource::onLoad() {
  const std::string path = sourcePath();
  PhDiagnostic told = PhDiagnostic::ok("");
  std::shared_ptr<const PhSampleMap> map;
  if (!path.empty())
    map = _impl->read(path, told);
  _impl->map.set(std::move(map));
  std::lock_guard lock(_impl->mutex);
  _impl->status = std::move(told);
}

void PhSampledInstrumentResource::onUnload() { _impl->map.set(nullptr); }
// What plays keeps the sounds it has until there are others.
void PhSampledInstrumentResource::onReload() { onLoad(); }
void PhSampledInstrumentResource::onEdited() { onLoad(); }

PH_REGISTRATION {
  using R = PhSampledInstrumentResource;
  PhType<R>("SampledInstrumentResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Media")
      .typeMeta(PhMeta::Label, "Sampled Instrument")
      .typeMeta(PhMeta::Description,
                "An instrument of recordings (.sfz), for a Sampler.")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Extensions, "sfz")
      .property("sourcePath", &R::sourcePath, &R::setSourcePath)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "SFZ instrument (*.sfz)")
      .meta(PhMeta::Description,
            "The file. Its recordings are where it says they are, beside it.")
      .readOnlyProperty("zoneCount", &R::zoneCount)
      .meta(PhMeta::Description, "How many parts it has.")
      .readOnlyProperty("status", &R::status);
}
