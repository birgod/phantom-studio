#include "network/PhShowMusic.hpp"

#include "PhEngine.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhHostClock.hpp"
#include "network/PhShowBytes.hpp"
#include "network/PhShowGroup.hpp"
#include "network/PhShowPlayback.hpp"

#include <cmath>

namespace {

using namespace std::chrono_literals;

constexpr std::string_view kBegins = "beat";
// How far the music may be from where the last word has it.
constexpr double kNear = 0.002;
// So far, it went on from elsewhere.
constexpr double kJump = 0.03;
// How often a small change is told, and followed.
constexpr auto kOften = 100ms;

double secondsOf(int64_t ns) { return static_cast<double>(ns) * 1e-9; }

} // namespace

uint64_t PhShowMusic::key() { return phShowKey("musical clock"); }

std::string PhShowMusic::toBytes(const Told &told) {
  PhShowWriter bytes(kBegins);
  bytes.number(static_cast<uint8_t>(told.playing))
      .number(told.quarter)
      .number(told.atNs)
      .number(told.tempo)
      .number(static_cast<uint8_t>(told.beatsPerBar))
      .number(static_cast<uint8_t>(told.beatUnit));
  return bytes.take();
}

std::optional<PhShowMusic::Told>
PhShowMusic::fromBytes(std::string_view bytes) {
  if (!bytes.starts_with(kBegins))
    return std::nullopt;
  PhShowReader reader(bytes.substr(kBegins.size()));
  Told told;
  told.playing = reader.number<uint8_t>() != 0;
  told.quarter = reader.number<double>();
  told.atNs = reader.number<int64_t>();
  told.tempo = reader.number<double>();
  told.beatsPerBar = reader.number<uint8_t>();
  told.beatUnit = reader.number<uint8_t>();
  if (!reader.isWhole() || !std::isfinite(told.quarter) ||
      !std::isfinite(told.tempo) || told.tempo <= 0.0)
    return std::nullopt;
  return told;
}

void PhShowMusic::lead(PhShowGroup &group) {
  const auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (!server)
    return;
  const PhMusicalClock &music = server->music();
  Told now{.playing = music.isPlaying(),
           .quarter = music.position(),
           .atNs = PhHostClock::now(),
           .tempo = music.tempo(),
           .beatsPerBar = music.beatsPerBar(),
           .beatUnit = music.beatUnit()};
  if (!now.playing && !_told)
    return;
  // One that is about to begin is there only then.
  if (const auto moment = music.momentOf(now.quarter))
    now.atNs += std::llround((*moment - server->mixTime()) * 1e9);
  if (_told) {
    const double off =
        now.playing ? (now.quarter - _told->quarter) * 60.0 / _told->tempo -
                          secondsOf(now.atNs - _told->atNs)
                    : now.quarter - _told->quarter;
    const bool jumped = now.playing != _told->playing || std::abs(off) > kJump;
    const bool changed = std::abs(off) > kNear || now.tempo != _told->tempo ||
                         now.beatsPerBar != _told->beatsPerBar ||
                         now.beatUnit != _told->beatUnit;
    if (!jumped && (!changed || Clock::now() < _next))
      return;
  }
  _next = Clock::now() + kOften;
  _told = now;
  group.share(key(), toBytes(now));
}

void PhShowMusic::follow(const PhShowGroup &group) {
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (!server || !group.isClockKnown())
    return;
  std::optional<Told> told;
  for (const PhShowValues &values : group.shared())
    if (values.key == key())
      told = fromBytes(*values.bytes);
  if (!told)
    return;
  const bool isNew = told != _told;
  if (!isNew && Clock::now() < _next)
    return;
  _next = Clock::now() + kOften;
  _told = told;

  PhMusicalClock &music = server->music();
  if (music.beatsPerBar() != told->beatsPerBar ||
      music.beatUnit() != told->beatUnit)
    music.setTimeSignature(told->beatsPerBar, told->beatUnit);
  if (!told->playing) {
    if (music.isPlaying())
      music.stop();
    if (isNew) {
      music.setTempo(told->tempo);
      music.seek(told->quarter);
    }
    return;
  }
  const double now = server->mixTime();
  const double since =
      secondsOf(group.leaderTime(PhHostClock::now()) - told->atNs);
  if (since < 0.0 && !music.isPlaying()) {
    music.setTempo(told->tempo);
    music.playAt(told->quarter, now - since);
  } else if (since >= 0.0) {
    music.follow(told->quarter + since * told->tempo / 60.0, now, told->tempo);
  }
}
