#include "scene/PhCueGridPlayer.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimelinePlayer.hpp"
#include "audio/PhBeatWait.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhShowClock.hpp"
#include "core/PhTransportProvider.hpp"
#include "graph/PhGraph.hpp"
#include "network/PhShowBytes.hpp"
#include "network/PhShowGroup.hpp"
#include "network/PhShowGroupServer.hpp"
#include "resource/control/PhCueGridResource.hpp"
#include "resource/control/PhSnapshotsResource.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/PhSceneTransport.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhSwitcherLayerComponent.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

namespace {

constexpr double kNever = std::numeric_limits<double>::infinity();
// The least there is between what follows and what it follows, for a grid of
// cells that are over at once not to go round within one frame.
constexpr double kShortest = 0.05;
// Of a state that is shown; it does not change for less.
constexpr double kProgressStep = 0.005;

// ── On the thread of what it is about ───────────────────────────────────────

PhLayer *layerOf(PhObject *object) {
  if (auto *component = dynamic_cast<PhLayerComponent *>(object))
    return component->layer();
  return dynamic_cast<PhLayer *>(object);
}

bool holds(PhLayer &branch, const std::string &id) {
  if (branch.id() == id)
    return true;
  for (auto *component : branch.allComponents())
    if (component->id() == id)
      return true;
  return std::ranges::any_of(branch.children(),
                             [&](PhLayer *child) { return holds(*child, id); });
}

// The nearest Switcher the object is in, and the child of it that has it.
struct Shown {
  PhSwitcherLayerComponent *switcher = nullptr;
  PhLayer *branch = nullptr;
};
Shown nearestSwitcher(PhObject *object) {
  for (PhLayer *layer = layerOf(object); layer; layer = layer->parent())
    if (auto *parent = layer->parent())
      if (auto *switcher = parent->getComponent<PhSwitcherLayerComponent>())
        return {switcher, layer};
  return {};
}

// In all the Switchers it is in.
void show(PhObject *object) {
  for (Shown at = nearestSwitcher(object); at.switcher;
       at = nearestSwitcher(at.switcher))
    at.switcher->show(*at.branch);
}

// Unless something else is shown in its place by now.
void hide(PhObject *object, const std::string &next) {
  const Shown at = nearestSwitcher(object);
  if (at.switcher && at.switcher->selectedChild() == at.branch &&
      (next.empty() || !holds(*at.branch, next)))
    at.switcher->setIndex(-1);
}

// How long it takes to go out of sight.
double fadeOf(PhObject *object) {
  const Shown at = nearestSwitcher(object);
  return at.switcher && at.switcher->transition() != PhTransition::Cut
             ? at.switcher->duration()
             : 0.0;
}

// `from` as a cell has it.
double placeIn(PhTransport &transport, const std::string &from) {
  if (from.empty())
    return 0.0;
  double seconds = 0.0;
  const char *end = from.data() + from.size();
  if (const auto read = std::from_chars(from.data(), end, seconds);
      read.ec == std::errc() && read.ptr == end)
    return std::isfinite(seconds) ? std::max(0.0, seconds) : 0.0;
  if (const auto *timeline = dynamic_cast<PhTimelinePlayer *>(&transport))
    if (const auto at = timeline->timeline().markerTime(from))
      return *at;
  return 0.0;
}

// It would play by itself as its scene starts, and again as a movie of it is
// open: from now on it is told when.
void takeOver(PhObject *object) {
  PhObject *provider = object;
  if (auto *layer = dynamic_cast<PhLayer *>(object))
    provider =
        dynamic_cast<PhObject *>(layer->getComponent<PhTransportProvider>());
  if (provider && provider->getProperty("playing").isValid())
    provider->setProperty("playing", PhVariant(false));
  if (PhTransport *transport = phFindTransport(object);
      transport && transport->isPlaying())
    transport->stop();
}

// ── What is known of a player ───────────────────────────────────────────────

struct Reading {
  bool isKnown = false;
  bool isThere = false;   // such an object
  bool hasPlayer = false; // that plays
  bool isCued = true;
  PhPlaybackState state = PhPlaybackState::Stopped;
  double position = 0.0;
  double at = 0.0; // of the mix clock
  double speed = 1.0;
  PhPlayRange range;
  bool loop = false;
  double fade = 0.0;

  // When it is over; never for what loops, and what plays nothing.
  double end() const {
    if (!hasPlayer || loop)
      return kNever;
    if (state == PhPlaybackState::Ended)
      return at;
    return state == PhPlaybackState::Playing && speed > 0.0 && range.end > 0.0
               ? at + std::max(0.0, range.end - position) / speed
               : kNever;
  }
  double positionAt(double moment) const {
    return state == PhPlaybackState::Playing ? position + (moment - at) * speed
                                             : position;
  }
  double progress() const {
    const double length = range.end - range.start;
    return hasPlayer && length > 0.0
               ? std::clamp((position - range.start) / length, 0.0, 1.0)
               : -1.0;
  }
};

struct Heard {
  std::mutex mutex;
  Reading last;
  bool isAsked = false; // a reading is on its way

  Reading get() {
    std::lock_guard lock(mutex);
    return last;
  }
};

void read(PhObject *object, Heard &heard, double now) {
  Reading next;
  next.isKnown = true;
  next.at = now;
  next.isThere = object != nullptr;
  if (object)
    next.fade = fadeOf(object);
  if (PhTransport *transport = object ? phFindTransport(object) : nullptr) {
    next.hasPlayer = true;
    next.isCued = transport->isCued() || transport->isPlaying();
    next.state = transport->playbackState();
    next.position = transport->positionAt(now);
    next.speed = transport->speed();
    next.range = transport->range();
    next.loop = transport->loop();
  }
  std::lock_guard lock(heard.mutex);
  heard.last = next;
  heard.isAsked = false;
}

// ── What comes next ─────────────────────────────────────────────────────────

struct Upcoming {
  int row = -1;
  bool stops = false;
  double atCount = kNever;  // of the quarters the tempo has counted
  double atMoment = kNever; // of the mix clock
  bool whenOver = false;
  double fromCount = 0.0;
  double fromMoment = 0.0;
};

double chance(uint64_t seed, uint64_t who, uint64_t count) {
  uint64_t x = seed * 0x9E3779B97F4A7C15u ^ (who + 1) * 0xBF58476D1CE4E5B9u ^
               (count + 1) * 0x94D049BB133111EBu;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9u;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBu;
  return static_cast<double>((x ^ (x >> 31)) >> 11) * 0x1.0p-53;
}

// What a grid does, as the machine that leads a show tells the others: what
// began last in each track, and with the rows.
struct Told {
  struct One {
    int32_t row = -1;
    uint32_t begun = 0;
    int64_t atNs = 0; // of the leader's clock
    bool operator==(const One &) const = default;
  };
  std::vector<One> tracks;
  One row;

  std::string bytes() const {
    PhShowWriter bytes;
    const auto put = [&](const One &one) {
      bytes.number(one.row).number(one.begun).number(one.atNs);
    };
    put(row);
    bytes.number(static_cast<uint32_t>(tracks.size()));
    for (const One &one : tracks)
      put(one);
    return bytes.take();
  }
  static std::optional<Told> from(std::string_view given) {
    PhShowReader bytes(given);
    const auto one = [&] {
      One read;
      read.row = bytes.number<int32_t>();
      read.begun = bytes.number<uint32_t>();
      read.atNs = bytes.number<int64_t>();
      return read;
    };
    Told told;
    told.row = one();
    for (auto left = bytes.number<uint32_t>(); left > 0 && bytes.isWhole();
         --left)
      told.tracks.push_back(one());
    return bytes.isWhole() ? std::optional(std::move(told)) : std::nullopt;
  }
};

} // namespace

struct PhCueGridPlayer::Impl {
  const PhObject &owner;
  std::unique_ptr<PhCueGridStage> stage;
  std::shared_ptr<const PhCueLayout> layout;
  PhAudioServer *audio = nullptr;
  double moment = 0.0; // of this step
  double now = 0.0;

  // A cell that plays, or is about to.
  struct Playing {
    int row = -1;
    PhCueCell cell;
    std::shared_ptr<Heard> heard = std::make_shared<Heard>();
    bool withRow = false;
    double at = 0.0;
    std::optional<Upcoming> upcoming;
  };
  struct Waiting {
    bool stops = false;
    Playing cue;
    PhBeatWait wait;
    std::optional<double> fixed; // the moment, where it waits for no line
    std::optional<double> at;    // once it is settled: everybody is told
  };
  struct Seat {
    std::optional<Playing> playing;
    std::optional<Waiting> waiting;
    uint32_t begun = 0;
    int64_t begunNs = 0;
    std::string error;
  };
  std::vector<Seat> seats;

  int row = -1;
  uint32_t rowsBegun = 0;
  std::optional<Upcoming> upcomingRow;
  struct WaitingRow {
    int row = -1;
    PhBeatWait wait;
    std::optional<double> fixed;
    std::optional<double> at;
  };
  std::optional<WaitingRow> waitingRow;

  // What was told to be ready, and from where.
  std::map<std::string, std::string> cued;
  // What still plays until it is out of sight, and when that is.
  std::map<std::string, double> leaving;
  std::string recallError;

  Told told;     // as the leader
  Told followed; // as a follower, what has been done of it
  bool isFollowing = false;
  std::vector<int> began; // rows, in this step

  explicit Impl(const PhObject &from) : owner(from) {}

  // Its object, on its own thread: at once where that is this one. Null when
  // there is none.
  void with(const std::string &id, std::function<void(PhObject *)> use) const {
    if (id.empty())
      return;
    const PhRef<PhObject> object = PhObjectRegistry::find(id);
    if (object && object.affinity() == owner.affinity()) {
      use(object.get());
      return;
    }
    auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    if (auto runtime = scenes ? scenes->findRuntimeForObject(id) : nullptr) {
      runtime->postTask([id, use = std::move(use)](PhScene &scene) {
        use(scene.findObjectById(id));
      });
      return;
    }
    // In no scene: a resource, whose player takes commands from any thread.
    use(object.get());
  }

  void look(Playing &cue) const {
    if (cue.cell.kind != PhCueCellKind::Play)
      return;
    {
      std::lock_guard lock(cue.heard->mutex);
      if (std::exchange(cue.heard->isAsked, true))
        return;
    }
    with(cue.cell.target, [heard = cue.heard, audio = audio](PhObject *object) {
      read(object, *heard, audio ? audio->mixTime() : 0.0);
    });
  }

  bool isInUse(const std::string &target) const {
    return leaving.contains(target) ||
           std::ranges::any_of(seats, [&](const Seat &seat) {
             return seat.playing && seat.playing->cell.target == target;
           });
  }

  // Finds its place ahead of time, so that it starts in an instant.
  void prepare(const PhCueCell &cell) {
    if (cell.kind != PhCueCellKind::Play || cell.keepsPlace ||
        cell.target.empty() || isInUse(cell.target))
      return;
    const auto [at, isNew] = cued.try_emplace(cell.target, cell.from);
    if (!isNew && at->second == cell.from)
      return;
    at->second = cell.from;
    with(cell.target, [from = cell.from](PhObject *object) {
      if (PhTransport *transport = object ? phFindTransport(object) : nullptr)
        transport->cue(placeIn(*transport, from));
    });
  }

  PhMusicalClock *music() const { return audio ? &audio->music() : nullptr; }
  double counted(double at) const {
    const auto *clock = music();
    return clock ? clock->counted(at) : at * 2.0;
  }

  std::optional<PhMusicalLength> lineOf(int track) const {
    std::string quantize;
    if (track >= 0)
      quantize = layout->tracks[static_cast<size_t>(track)].quantize;
    if (quantize.empty())
      quantize = stage->grid().quantize();
    return PhMusicalLength::parse(quantize);
  }

  // The moment something begins that waits for `line`; nothing yet. As a
  // Transport node has it (PhGraphTransportControl).
  void begin(PhBeatWait &wait, std::optional<double> &fixed, int track) const {
    if (const auto line = lineOf(track); line && music())
      wait.begin(*line);
    else
      fixed = moment;
  }
  std::optional<double> due(PhBeatWait &wait,
                            const std::optional<double> &fixed) const {
    if (fixed)
      return *fixed <= now + PhGraph::kStartLead ? fixed : std::nullopt;
    const auto line =
        wait.due(*music(), now, PhShowClock::lead(PhBeatWait::kReach),
                 PhGraph::kStartLead);
    return line && !music()->isPlaying() ? std::optional(moment) : line;
  }

  // ── Asking ───────────────────────────────────────────────────────────────

  void ask(int track, int row, bool withRow, std::optional<double> at = {}) {
    if (track < 0 || track >= static_cast<int>(seats.size()))
      return;
    const PhCueCell *cell = layout->cell(track, row);
    if (!cell)
      return;
    Seat &seat = seats[static_cast<size_t>(track)];
    Waiting next;
    next.stops = cell->kind == PhCueCellKind::Stop;
    next.cue.row = row;
    next.cue.cell = *cell;
    next.cue.withRow = withRow;
    next.fixed = at;
    if (!at)
      begin(next.wait, next.fixed, track);
    prepare(*cell);
    seat.waiting = std::move(next);
  }
  void askStop(int track, std::optional<double> at = {}) {
    if (track < 0 || track >= static_cast<int>(seats.size()))
      return;
    Seat &seat = seats[static_cast<size_t>(track)];
    if (!seat.playing) {
      seat.waiting.reset();
      return;
    }
    Waiting next;
    next.stops = true;
    next.fixed = at;
    if (!at)
      begin(next.wait, next.fixed, track);
    seat.waiting = std::move(next);
  }
  void askRow(int row, std::optional<double> at = {}) {
    if (row < 0 || row >= static_cast<int>(layout->rows.size()))
      return;
    WaitingRow next;
    next.row = row;
    next.fixed = at;
    if (!at)
      begin(next.wait, next.fixed, -1);
    waitingRow = std::move(next);
    for (int track = 0; track < static_cast<int>(seats.size()); ++track)
      ask(track, row, true, at);
  }
  void askStopAll(std::optional<double> at = {}) {
    waitingRow.reset();
    upcomingRow.reset();
    for (int track = 0; track < static_cast<int>(seats.size()); ++track)
      askStop(track, at);
  }

  // ── By itself ────────────────────────────────────────────────────────────

  // One of what `next` says, chosen as the one before begins, for it to be
  // ready. `rows` are those there are, in their order.
  std::optional<Upcoming> choose(const PhCueNext &next, int from,
                                 const std::vector<int> &rows, double at,
                                 uint64_t who, uint64_t count) const {
    std::vector<PhCueChoice> choices = phCueChoices(next.then);
    if (choices.empty() || rows.empty())
      return std::nullopt;
    double sum = 0.0;
    for (const PhCueChoice &choice : choices)
      sum += choice.weight;
    const auto seed = static_cast<uint64_t>(stage->grid().seed());
    double left = chance(seed, who, 2 * count) * sum;
    size_t chosen = 0;
    while (chosen + 1 < choices.size() && left >= choices[chosen].weight)
      left -= choices[chosen++].weight;
    const std::string &what = choices[chosen].what;

    Upcoming upcoming;
    const auto after = std::ranges::upper_bound(rows, from);
    const auto before = std::ranges::lower_bound(rows, from);
    const auto any = [&](const std::vector<int> &of) {
      const auto place = static_cast<size_t>(chance(seed, who, 2 * count + 1) *
                                             static_cast<double>(of.size()));
      return of[std::min(place, of.size() - 1)];
    };
    if (what == "stop") {
      upcoming.stops = true;
    } else if (what == "again") {
      upcoming.row = from;
    } else if (what == "next") {
      upcoming.row = after != rows.end() ? *after : rows.front();
    } else if (what == "previous") {
      upcoming.row = before != rows.begin() ? *std::prev(before) : rows.back();
    } else if (what == "first") {
      upcoming.row = rows.front();
    } else if (what == "last") {
      upcoming.row = rows.back();
    } else if (what == "any") {
      upcoming.row = any(rows);
    } else if (what == "other") {
      std::vector<int> others = rows;
      std::erase(others, from);
      upcoming.row = others.empty() ? from : any(others);
    } else {
      upcoming.row = layout->rowOf(PhVariant(what));
      if (std::ranges::find(rows, upcoming.row) == rows.end())
        return std::nullopt;
    }

    upcoming.fromMoment = at;
    upcoming.fromCount = counted(at);
    if (const auto length = PhMusicalLength::parse(next.after)) {
      const auto *clock = music();
      if (length->unit == PhMusicalLength::Unit::Seconds)
        upcoming.atMoment = at + std::max(length->amount, kShortest);
      else
        upcoming.atCount =
            upcoming.fromCount +
            length->amount *
                (length->unit != PhMusicalLength::Unit::Bars ? 1.0
                 : clock ? 4.0 * clock->beatsPerBar() / clock->beatUnit()
                         : 4.0);
    } else {
      upcoming.whenOver = true;
    }
    return upcoming;
  }
  std::vector<int> rowsIn(int track) const {
    std::vector<int> rows;
    for (int row = 0; row < static_cast<int>(layout->rows.size()); ++row)
      if (track < 0 || layout->cell(track, row))
        rows.push_back(row);
    return rows;
  }

  double endOf(const Playing &cue) const {
    if (cue.cell.kind == PhCueCellKind::Recall)
      return cue.at + std::max(cue.cell.duration, kShortest);
    const Reading reading = cue.heard->get();
    return reading.at < cue.at ? kNever
                               : std::max(reading.end(), cue.at + kShortest);
  }
  // When it comes, `end` being when what it follows is over.
  double momentOf(const Upcoming &next, double end) const {
    if (next.whenOver)
      return end;
    if (next.atCount == kNever)
      return next.atMoment;
    const auto *clock = music();
    const double tempo = clock ? clock->tempo() : 120.0;
    return std::max(now + (next.atCount - counted(now)) * 60.0 / tempo,
                    next.fromMoment + kShortest);
  }
  double progressOf(const Upcoming &next, double end) const {
    if (next.whenOver)
      return end < kNever && end > next.fromMoment
                 ? (now - next.fromMoment) / (end - next.fromMoment)
                 : -1.0;
    return next.atCount < kNever
               ? (counted(now) - next.fromCount) /
                     (next.atCount - next.fromCount)
               : (now - next.fromMoment) / (next.atMoment - next.fromMoment);
  }
  // When the last of what the row began is over, of what ends at all.
  double endOfRow() const {
    double end = -1.0;
    for (const Seat &seat : seats)
      if (seat.playing && seat.playing->withRow && seat.playing->row == row)
        if (const double one = endOf(*seat.playing); one < kNever)
          end = std::max(end, one);
    return end < 0.0 ? kNever : end;
  }
  // The row says what comes after what it began.
  bool isLedByRow(const Seat &seat) const {
    return upcomingRow && seat.playing->withRow && seat.playing->row == row;
  }

  void goOn() {
    if (upcomingRow && upcomingRow->row >= 0)
      for (const PhCueCell &cell :
           layout->rows[static_cast<size_t>(upcomingRow->row)].cells)
        prepare(cell);
    const double soon = now + PhGraph::kStartLead + kShortest;
    if (upcomingRow && !waitingRow)
      if (const double at = momentOf(*upcomingRow, endOfRow()); at <= soon) {
        const Upcoming next = *std::exchange(upcomingRow, std::nullopt);
        if (next.stops)
          askStopAll(at);
        else
          askRow(next.row, at);
      }
    for (size_t i = 0; i < seats.size(); ++i) {
      Seat &seat = seats[i];
      if (!seat.playing || !seat.playing->upcoming || seat.waiting ||
          isLedByRow(seat))
        continue;
      if (const auto *cell =
              layout->cell(static_cast<int>(i), seat.playing->upcoming->row))
        prepare(*cell);
      const double at = momentOf(*seat.playing->upcoming, endOf(*seat.playing));
      if (at > soon)
        continue;
      const Upcoming next =
          *std::exchange(seat.playing->upcoming, std::nullopt);
      if (next.stops)
        askStop(static_cast<int>(i), at);
      else
        ask(static_cast<int>(i), next.row, false, at);
    }
  }

  // ── On its line ──────────────────────────────────────────────────────────

  void send(Seat &seat, double at) {
    Waiting &next = *seat.waiting;
    next.at = at;
    const PhCueCell &cell = next.cue.cell;
    const bool plays = !next.stops && cell.kind == PhCueCellKind::Play;
    const std::string before =
        seat.playing && seat.playing->cell.kind == PhCueCellKind::Play
            ? seat.playing->cell.target
            : std::string();
    if (plays) {
      std::optional<double> place;
      if (cell.keepsPlace && !before.empty())
        if (const Reading reading = seat.playing->heard->get();
            reading.hasPlayer)
          place = reading.positionAt(at);
      with(cell.target, [at, place, from = cell.from](PhObject *object) {
        PhTransport *transport = object ? phFindTransport(object) : nullptr;
        if (!transport)
          return;
        double position = place ? *place : placeIn(*transport, from);
        const PhPlayRange range = transport->range();
        if (place && range.end > range.start && position >= range.end)
          position = range.start +
                     std::fmod(position - range.start, range.end - range.start);
        // One that ran to its end would go back to 0.
        if (transport->playbackState() == PhPlaybackState::Ended)
          transport->stop();
        transport->playAt(at, position);
      });
      cued.erase(cell.target);
      leaving.erase(cell.target);
    }
    if (!before.empty() && !(plays && before == cell.target))
      with(before, [at](PhObject *object) {
        PhTransport *transport = object ? phFindTransport(object) : nullptr;
        if (transport && transport->isPlaying() && fadeOf(object) <= 0.0)
          transport->pauseAt(at);
      });
  }

  void land(int track, Seat &seat) {
    Waiting next = std::move(*seat.waiting);
    seat.waiting.reset();
    const PhCueCell &cell = next.cue.cell;
    const bool plays = !next.stops && cell.kind == PhCueCellKind::Play;
    if (plays)
      with(cell.target, [](PhObject *object) { show(object); });
    if (seat.playing && seat.playing->cell.kind == PhCueCellKind::Play &&
        !(plays && seat.playing->cell.target == cell.target)) {
      const std::string &before = seat.playing->cell.target;
      leaving[before] = *next.at + seat.playing->heard->get().fade;
      with(before, [to = plays ? cell.target : std::string()](
                       PhObject *object) { hide(object, to); });
    }
    if (!next.stops && cell.kind == PhCueCellKind::Recall)
      recall(cell, cell.duration);
    if (next.stops) {
      seat.playing.reset();
      return;
    }
    next.cue.at = *next.at;
    ++seat.begun;
    seat.begunNs = PhHostClock::now();
    next.cue.upcoming =
        choose(cell.next, next.cue.row, rowsIn(track), next.cue.at,
               static_cast<uint64_t>(track) + 1, seat.begun);
    seat.playing = std::move(next.cue);
  }

  void recall(const PhCueCell &cell, double seconds) {
    const auto snapshots = stage->grid().snapshots().shared();
    if (!snapshots) {
      recallError = "no snapshots: choose a Snapshots asset for the grid";
      return;
    }
    try {
      snapshots->recall(cell.snapshot, seconds);
      recallError.clear();
    } catch (const std::invalid_argument &e) {
      recallError = e.what();
    }
  }

  void landRow() {
    const WaitingRow next = *std::exchange(waitingRow, std::nullopt);
    row = next.row;
    ++rowsBegun;
    began.push_back(row);
    const PhCueRow &line = layout->rows[static_cast<size_t>(row)];
    if (line.tempo > 0.0 && music())
      music()->setTempo(line.tempo);
    upcomingRow = choose(line.next, row, rowsIn(-1), *next.at, 0, rowsBegun);
  }

  void settle() {
    // Of everything first: where the music begins with it, the lines are other
    // ones from then on.
    std::optional<double> begins;
    const auto settleOne = [&](auto &one, bool plays) {
      if (one.at)
        return false;
      const auto at = due(one.wait, one.fixed);
      if (!at)
        return false;
      one.at = at;
      if (plays)
        begins = begins ? std::min(*begins, *at) : *at;
      return true;
    };
    told.tracks.resize(seats.size());
    if (waitingRow && settleOne(*waitingRow, true))
      note(told.row, waitingRow->row, *waitingRow->at);
    std::vector<Seat *> settled;
    for (size_t i = 0; i < seats.size(); ++i)
      if (auto &waiting = seats[i].waiting;
          waiting && settleOne(*waiting, !waiting->stops)) {
        settled.push_back(&seats[i]);
        note(told.tracks[i], waiting->stops ? -1 : waiting->cue.row,
             *waiting->at);
      }
    if (auto *clock = music();
        begins && clock && !clock->isPlaying() && stage->grid().startsMusic())
      clock->playAt(0.0, *begins);
    for (Seat *seat : settled)
      send(*seat, *seat->waiting->at);

    // The row first: it says what comes after its cells.
    if (waitingRow && waitingRow->at && now >= *waitingRow->at)
      landRow();
    for (size_t i = 0; i < seats.size(); ++i)
      if (seats[i].waiting && seats[i].waiting->at &&
          now >= *seats[i].waiting->at)
        land(static_cast<int>(i), seats[i]);

    for (auto at = leaving.begin(); at != leaving.end();) {
      if (now < at->second) {
        ++at;
        continue;
      }
      with(at->first, [](PhObject *object) {
        if (PhTransport *transport = object ? phFindTransport(object) : nullptr)
          transport->pause();
      });
      at = leaving.erase(at);
    }
  }

  // ── With other machines ──────────────────────────────────────────────────

  static std::shared_ptr<PhShowGroup> group() {
    auto *server = PhEngine::instance().findSubsystem<PhShowGroupServer>();
    return server ? server->group() : nullptr;
  }
  uint64_t key() const { return phShowKey("cue-grid/" + stage->grid().id()); }

  // As soon as it is settled, for it to be there in time.
  void note(Told::One &one, int next, double at) const {
    one.row = next;
    ++one.begun;
    one.atNs = PhHostClock::now() + std::llround((at - now) * 1e9);
  }

  // What the leader does, where it is known to play this grid.
  static std::optional<Told> toldBy(const PhShowGroup &group, uint64_t key) {
    if (group.leads() || group.state() != PhShowGroupState::Following)
      return std::nullopt;
    for (const PhShowValues &values : group.shared())
      if (values.key == key && values.bytes && !values.bytes->empty())
        return Told::from(*values.bytes);
    return std::nullopt;
  }
  // Its players are put where the leader's are with everything else that plays
  // in the scenes (PhShowPlaying).
  void follow(const Told &there, const PhShowGroup &group) {
    if (!std::exchange(isFollowing, true)) {
      followed = {};
      for (Seat &seat : seats) {
        seat.waiting.reset();
        if (seat.playing)
          seat.playing->upcoming.reset();
      }
      waitingRow.reset();
      upcomingRow.reset();
    }
    followed.tracks.resize(seats.size());
    const int64_t leaderNs = group.leaderTime(PhHostClock::now());
    if (there.row != followed.row && leaderNs >= there.row.atNs) {
      const bool isNew = followed.row.begun != 0;
      followed.row = there.row;
      row = there.row.row < static_cast<int>(layout->rows.size())
                ? there.row.row
                : -1;
      if (row >= 0 && (isNew || leaderNs - there.row.atNs < 1'000'000'000)) {
        ++rowsBegun;
        began.push_back(row);
      }
    }
    for (size_t i = 0; i < seats.size() && i < there.tracks.size(); ++i) {
      const Told::One &one = there.tracks[i];
      if (one == followed.tracks[i] || leaderNs < one.atNs)
        continue;
      followed.tracks[i] = one;
      adopt(static_cast<int>(i), one,
            static_cast<double>(leaderNs - one.atNs) * 1e-9);
    }
  }
  void adopt(int track, const Told::One &one, double since) {
    Seat &seat = seats[static_cast<size_t>(track)];
    const PhCueCell *cell = layout->cell(track, one.row);
    const std::string before =
        seat.playing && seat.playing->cell.kind == PhCueCellKind::Play
            ? seat.playing->cell.target
            : std::string();
    const bool plays = cell && cell->kind == PhCueCellKind::Play;
    if (plays)
      with(cell->target, [](PhObject *object) { show(object); });
    if (!before.empty() && !(plays && cell->target == before))
      with(before, [to = plays ? cell->target : std::string()](
                       PhObject *object) { hide(object, to); });
    seat.playing.reset();
    if (!cell || cell->kind == PhCueCellKind::Stop)
      return;
    if (cell->kind == PhCueCellKind::Recall)
      recall(*cell, std::max(0.0, cell->duration - since));
    ++seat.begun;
    seat.begunNs = PhHostClock::now();
    seat.playing.emplace();
    seat.playing->row = one.row;
    seat.playing->cell = *cell;
    seat.playing->at = now - since;
  }

  // ── As it is ─────────────────────────────────────────────────────────────

  // The grid was edited while it plays: what plays goes on, wherever its cell
  // is now.
  void relay() {
    const auto next = stage->grid().layout();
    if (next == layout)
      return;
    const auto before = std::exchange(layout, next);
    const auto movedTo = [&](int from) {
      if (from < 0 || !before)
        return -1;
      const std::string &name = before->rows[static_cast<size_t>(from)].name;
      const auto isIt = [&](size_t at) {
        return at < layout->rows.size() && layout->rows[at].name == name;
      };
      if (isIt(static_cast<size_t>(from)))
        return from;
      for (size_t at = 0; at < layout->rows.size(); ++at)
        if (!name.empty() && isIt(at))
          return static_cast<int>(at);
      return from < static_cast<int>(layout->rows.size()) ? from : -1;
    };
    // A track that is gone takes what it plays with it.
    for (size_t i = layout->tracks.size(); i < seats.size(); ++i)
      if (seats[i].playing)
        leaving[seats[i].playing->cell.target] = now;
    seats.resize(layout->tracks.size());
    row = movedTo(row);
    if (upcomingRow && !upcomingRow->stops &&
        (upcomingRow->row = movedTo(upcomingRow->row)) < 0)
      upcomingRow.reset();
    if (waitingRow && (waitingRow->row = movedTo(waitingRow->row)) < 0)
      waitingRow.reset();
    for (Seat &seat : seats) {
      if (seat.playing) {
        seat.playing->row = movedTo(seat.playing->row);
        if (auto &next = seat.playing->upcoming)
          if (!next->stops && (next->row = movedTo(next->row)) < 0)
            next.reset();
      }
      if (seat.waiting)
        seat.waiting->cue.row = movedTo(seat.waiting->cue.row);
    }
  }

  void take() {
    using Ask = PhCueGridStage::Ask;
    for (const PhCueGridStage::Request &request : stage->take())
      switch (request.ask) {
      case Ask::Row:
        askRow(request.row);
        break;
      case Ask::Cell:
        ask(request.track, request.row, false);
        break;
      case Ask::NextRow:
        askRow((waitingRow ? waitingRow->row : row) + 1);
        break;
      case Ask::StopTrack:
        askStop(request.track);
        break;
      case Ask::StopAll:
        askStopAll();
        break;
      }
  }

  std::string problemOf(const Playing &cue) const {
    if (cue.cell.kind == PhCueCellKind::Recall)
      return recallError;
    const Reading reading = cue.heard->get();
    if (cue.cell.target.empty())
      return "nothing to play is chosen";
    return reading.isKnown && !reading.isThere ? "what it plays is not there"
                                               : std::string();
  }

  void publish() {
    const auto stepped = [](double progress) {
      return progress < 0.0
                 ? -1.0
                 : std::round(std::min(progress, 1.0) / kProgressStep) *
                       kProgressStep;
    };
    PhCueGridState state;
    state.isRunning = true;
    state.row = row;
    state.rowsBegun = rowsBegun;
    state.waitingRow = waitingRow ? waitingRow->row : -1;
    if (upcomingRow) {
      state.upcomingRow = upcomingRow->row;
      state.rowProgress = stepped(progressOf(*upcomingRow, endOfRow()));
    }
    for (Seat &seat : seats) {
      PhCueGridState::Track track;
      track.begun = seat.begun;
      track.begunNs = seat.begunNs;
      seat.error.clear();
      if (seat.playing) {
        track.row = seat.playing->row;
        seat.error = problemOf(*seat.playing);
        const bool isLed = isLedByRow(seat);
        if (seat.playing->upcoming && !isLed) {
          track.upcoming = seat.playing->upcoming->row;
          track.progress = stepped(
              progressOf(*seat.playing->upcoming, endOf(*seat.playing)));
        } else {
          track.progress = stepped(seat.playing->heard->get().progress());
        }
      }
      if (seat.waiting) {
        track.waiting = seat.waiting->stops ? -1 : seat.waiting->cue.row;
        track.isStopping = seat.waiting->stops;
        if (!seat.waiting->stops &&
            seat.waiting->cue.cell.kind == PhCueCellKind::Play) {
          track.isReady = seat.waiting->cue.heard->get().isCued;
          if (seat.error.empty())
            seat.error = problemOf(seat.waiting->cue);
        }
      }
      track.error = seat.error;
      state.tracks.push_back(std::move(track));
    }
    stage->show(std::move(state));
  }

  std::set<std::string> targets() const {
    std::set<std::string> all;
    for (const PhCueRow &line : layout->rows)
      for (const PhCueCell &cell : line.cells)
        if (cell.kind == PhCueCellKind::Play && !cell.target.empty())
          all.insert(cell.target);
    return all;
  }
};

PhCueGridPlayer::PhCueGridPlayer(const PhObject &owner)
    : _impl(std::make_unique<Impl>(owner)) {}
PhCueGridPlayer::~PhCueGridPlayer() { end(); }

bool PhCueGridPlayer::begin(const std::shared_ptr<PhCueGridResource> &grid) {
  end();
  auto stage = grid ? grid->play() : nullptr;
  if (!stage)
    return false;
  _impl->stage = std::move(stage);
  _impl->layout = grid->layout();
  _impl->seats.resize(_impl->layout->tracks.size());
  _impl->audio = PhEngine::instance().findSubsystem<PhAudioServer>();
  for (const std::string &target : _impl->targets())
    _impl->with(target, [](PhObject *object) {
      if (object)
        takeOver(object);
    });
  return true;
}

void PhCueGridPlayer::end() {
  if (!_impl->stage)
    return;
  std::set<std::string> playing;
  for (const Impl::Seat &seat : _impl->seats) {
    if (seat.playing)
      playing.insert(seat.playing->cell.target);
    if (seat.waiting && seat.waiting->at)
      playing.insert(seat.waiting->cue.cell.target);
  }
  for (const auto &[target, until] : _impl->leaving)
    playing.insert(target);
  for (const std::string &target : playing)
    _impl->with(target, [](PhObject *object) {
      if (PhTransport *transport = object ? phFindTransport(object) : nullptr)
        transport->stop();
    });
  if (const auto group = Impl::group(); group && group->leads())
    group->share(_impl->key(), {});
  const PhObject &owner = _impl->owner;
  _impl = std::make_unique<Impl>(owner);
}

bool PhCueGridPlayer::isPlaying() const { return _impl->stage != nullptr; }

std::vector<int> PhCueGridPlayer::step(double moment) {
  if (!_impl->stage)
    return {};
  _impl->moment = moment;
  _impl->now = moment - PhShowClock::lead(PhGraph::kStartLead);
  _impl->began.clear();
  _impl->relay();
  for (Impl::Seat &seat : _impl->seats) {
    if (seat.playing)
      _impl->look(*seat.playing);
    if (seat.waiting)
      _impl->look(seat.waiting->cue);
  }
  const auto group = Impl::group();
  if (const auto there =
          group ? Impl::toldBy(*group, _impl->key()) : std::nullopt) {
    _impl->stage->take(); // it is asked for over there
    _impl->follow(*there, *group);
  } else {
    _impl->isFollowing = false;
    _impl->take();
    _impl->goOn();
    _impl->settle();
    if (group && group->leads())
      group->share(_impl->key(), _impl->told.bytes());
  }
  _impl->publish();
  return _impl->began;
}

std::string PhCueGridPlayer::error() const {
  for (const Impl::Seat &seat : _impl->seats)
    if (!seat.error.empty())
      return seat.error;
  return _impl->recallError;
}
