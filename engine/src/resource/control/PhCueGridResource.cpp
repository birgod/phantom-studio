#include "resource/control/PhCueGridResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "audio/PhMusicalText.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhListValue.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhSnapshotsResource.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <mutex>
#include <utility>

namespace {

// More than these wait only when nobody takes them.
constexpr size_t kMostAsked = 256;

const std::vector<std::pair<PhCueCellKind, std::string>> kKinds = {
    {PhCueCellKind::Leave, "leave"},
    {PhCueCellKind::Play, "play"},
    {PhCueCellKind::Recall, "recall"},
    {PhCueCellKind::Stop, "stop"}};

std::string trimmed(std::string_view text) {
  const size_t first = text.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos)
    return {};
  return std::string(
      text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1));
}

double numberOf(const PhVariant &value) {
  const auto numbers = PhNumericValue::from(value);
  const double number =
      numbers && numbers->count() == 1 ? numbers->numbers[0] : 0.0;
  return std::isfinite(number) ? std::max(0.0, number) : 0.0;
}

// The one of that name, else of that number, counted from 1.
template <typename Named>
int placeOf(const std::vector<Named> &all, const PhVariant &value) {
  if (!value.isValid())
    return -1;
  const std::string text = phValueText(value);
  if (value.isString())
    if (const auto found = std::ranges::find(all, text, &Named::name);
        found != all.end())
      return static_cast<int>(found - all.begin());
  double number = 0.0;
  if (const auto numbers = PhNumericValue::from(value);
      numbers && numbers->count() == 1)
    number = numbers->numbers[0];
  else if (value.isString())
    number = value.toReal();
  return number >= 1.0 && number <= static_cast<double>(all.size()) &&
                 number == std::floor(number)
             ? static_cast<int>(number) - 1
             : -1;
}

// Only what is not as it would be anyway, for a file to be short.
void put(PhValueObject &object, const char *name, const std::string &text) {
  if (!text.empty())
    object[name] = PhVariant(text);
}
void put(PhValueObject &object, const char *name, double number) {
  if (number != 0.0)
    object[name] = PhVariant(number);
}
void put(PhValueObject &object, const PhCueNext &next) {
  put(object, "after", next.after);
  put(object, "then", next.then);
}
PhCueNext nextFrom(PhValueObject &members) {
  return {phValueText(members["after"]), phValueText(members["then"])};
}

} // namespace

const PhCueCell *PhCueLayout::cell(int track, int row) const {
  if (row < 0 || row >= static_cast<int>(rows.size()) || track < 0 ||
      track >= static_cast<int>(tracks.size()))
    return nullptr;
  const auto &cells = rows[static_cast<size_t>(row)].cells;
  const auto at = static_cast<size_t>(track);
  return at < cells.size() && !cells[at].isEmpty() ? &cells[at] : nullptr;
}

int PhCueLayout::rowOf(const PhVariant &nameOrNumber) const {
  return placeOf(rows, nameOrNumber);
}
int PhCueLayout::trackOf(const PhVariant &nameOrNumber) const {
  return placeOf(tracks, nameOrNumber);
}

PhVariant PhCueLayout::toValue() const {
  PhValueList columns;
  for (const PhCueTrack &track : tracks) {
    PhValueObject made{{"name", PhVariant(track.name)}};
    put(made, "quantize", track.quantize);
    columns.push_back(phObjectValue(std::move(made)));
  }
  PhValueList lines;
  for (const PhCueRow &row : rows) {
    PhValueObject made{{"name", PhVariant(row.name)}};
    put(made, "tempo", row.tempo);
    put(made, row.next);
    PhValueList cells;
    for (size_t i = 0; i < row.cells.size() && i < tracks.size(); ++i) {
      const PhCueCell &cell = row.cells[i];
      if (cell.isEmpty())
        continue;
      PhValueObject one{
          {"track", PhVariant(static_cast<double>(i + 1))},
          {"kind",
           PhVariant(std::ranges::find(kKinds, cell.kind,
                                       &decltype(kKinds)::value_type::first)
                         ->second)}};
      put(one, "name", cell.name);
      put(one, "target", cell.target);
      put(one, "from", cell.from);
      if (cell.keepsPlace)
        one["keepsPlace"] = PhVariant(true);
      put(one, "snapshot", cell.snapshot);
      put(one, "duration", cell.duration);
      put(one, cell.next);
      cells.push_back(phObjectValue(std::move(one)));
    }
    made["cells"] = phListValue(std::move(cells));
    lines.push_back(phObjectValue(std::move(made)));
  }
  return phObjectValue({{"tracks", phListValue(std::move(columns))},
                        {"rows", phListValue(std::move(lines))}});
}

PhCueLayout PhCueLayout::from(const PhVariant &value) {
  PhCueLayout layout;
  PhValueObject whole = phMembersOf(value);
  for (const PhVariant &each : phItemsOf(whole["tracks"])) {
    PhValueObject members = phMembersOf(each);
    layout.tracks.push_back(
        {phValueText(members["name"]), phValueText(members["quantize"])});
  }
  for (const PhVariant &each : phItemsOf(whole["rows"])) {
    PhValueObject members = phMembersOf(each);
    PhCueRow row;
    row.name = phValueText(members["name"]);
    row.tempo = numberOf(members["tempo"]);
    row.next = nextFrom(members);
    row.cells.resize(layout.tracks.size());
    for (const PhVariant &one : phItemsOf(members["cells"])) {
      PhValueObject cell = phMembersOf(one);
      const int track = layout.trackOf(cell["track"]);
      const auto kind =
          std::ranges::find(kKinds, phValueText(cell["kind"]),
                            &decltype(kKinds)::value_type::second);
      if (track < 0 || kind == kKinds.end())
        continue;
      PhCueCell &made = row.cells[static_cast<size_t>(track)];
      made.kind = kind->first;
      made.name = phValueText(cell["name"]);
      made.target = phValueText(cell["target"]);
      made.from = phValueText(cell["from"]);
      made.keepsPlace =
          cell["keepsPlace"].isValid() && cell["keepsPlace"].toBool();
      made.snapshot = phValueText(cell["snapshot"]);
      made.duration = numberOf(cell["duration"]);
      made.next = nextFrom(cell);
    }
    layout.rows.push_back(std::move(row));
  }
  return layout;
}

std::vector<PhCueChoice> phCueChoices(std::string_view then) {
  std::vector<PhCueChoice> choices;
  while (!then.empty()) {
    const size_t end = std::min(then.find(','), then.size());
    std::string what = trimmed(then.substr(0, end));
    then.remove_prefix(std::min(end + 1, then.size()));
    double weight = 1.0;
    if (const size_t colon = what.rfind(':'); colon != std::string::npos) {
      const std::string number = trimmed(what.substr(colon + 1));
      // A name may have one in it.
      if (!number.empty() &&
          number.find_first_not_of("0123456789.") == std::string::npos) {
        weight = PhVariant(number).toReal();
        what = trimmed(what.substr(0, colon));
      }
    }
    if (!what.empty() && weight > 0.0)
      choices.push_back({std::move(what), weight});
  }
  return choices;
}

struct PhCueGridResource::Impl {
  mutable std::mutex mutex;
  std::shared_ptr<const PhCueLayout> layout =
      std::make_shared<const PhCueLayout>();
  std::string quantize = "1 bar";
  bool startsMusic = true;
  PhRef<PhSnapshotsResource> snapshots;
  int seed = 0;

  bool isPlayed = false;
  std::deque<PhCueGridStage::Request> asked;
  std::shared_ptr<const PhCueGridState> state =
      std::make_shared<const PhCueGridState>();
  uint64_t stateRevision = 1;

  void ask(PhCueGridStage::Request request) {
    std::lock_guard lock(mutex);
    if (!isPlayed)
      return;
    asked.push_back(request);
    if (asked.size() > kMostAsked)
      asked.pop_front();
  }
  // Under the mutex.
  void show(PhCueGridState next) {
    if (*state == next)
      return;
    state = std::make_shared<const PhCueGridState>(std::move(next));
    ++stateRevision;
  }
};

PhCueGridResource::PhCueGridResource() : _impl(std::make_unique<Impl>()) {}
PhCueGridResource::~PhCueGridResource() = default;

std::shared_ptr<const PhCueLayout> PhCueGridResource::layout() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->layout;
}

void PhCueGridResource::setLayout(PhCueLayout layout) {
  for (PhCueRow &row : layout.rows)
    row.cells.resize(layout.tracks.size());
  {
    std::lock_guard lock(_impl->mutex);
    if (*_impl->layout == layout)
      return;
    _impl->layout = std::make_shared<const PhCueLayout>(std::move(layout));
  }
  markDirty();
  notifyPropertyChanged("cues");
}

PhVariant PhCueGridResource::cues() const { return layout()->toValue(); }
void PhCueGridResource::setCues(const PhVariant &cues) {
  setLayout(PhCueLayout::from(cues));
}

std::string PhCueGridResource::quantize() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->quantize;
}
void PhCueGridResource::setQuantize(const std::string &quantize) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->quantize == quantize)
      return;
    _impl->quantize = quantize;
  }
  notifyPropertyChanged("quantize");
}
std::string PhCueGridResource::quantizeOptions() const {
  return "\tat once\n" + PhMusicalLength::options();
}

bool PhCueGridResource::startsMusic() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->startsMusic;
}
void PhCueGridResource::setStartsMusic(bool starts) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->startsMusic == starts)
      return;
    _impl->startsMusic = starts;
  }
  notifyPropertyChanged("startsMusic");
}

PhRef<PhSnapshotsResource> PhCueGridResource::snapshots() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->snapshots.shared();
}
void PhCueGridResource::setSnapshots(PhRef<PhSnapshotsResource> snapshots) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->snapshots.shared() == snapshots.shared())
      return;
    _impl->snapshots = snapshots.shared();
  }
  notifyPropertyChanged("snapshots");
}

int PhCueGridResource::seed() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->seed;
}
void PhCueGridResource::setSeed(int seed) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->seed == seed)
      return;
    _impl->seed = seed;
  }
  notifyPropertyChanged("seed");
}

std::string PhCueGridResource::rowOptions() const {
  std::string options;
  for (const PhCueRow &row : layout()->rows)
    if (!row.name.empty())
      options += row.name + "\n";
  return options;
}

void PhCueGridResource::launch(int row) {
  _impl->ask({PhCueGridStage::Ask::Row, -1, row});
}
void PhCueGridResource::launchCell(int track, int row) {
  _impl->ask({PhCueGridStage::Ask::Cell, track, row});
}
void PhCueGridResource::launchNext() {
  _impl->ask({PhCueGridStage::Ask::NextRow, -1, -1});
}
void PhCueGridResource::stopTrack(int track) {
  _impl->ask({PhCueGridStage::Ask::StopTrack, track, -1});
}
void PhCueGridResource::stopAll() {
  _impl->ask({PhCueGridStage::Ask::StopAll, -1, -1});
}
bool PhCueGridResource::launchRow(const PhVariant &nameOrNumber) {
  const int row = layout()->rowOf(nameOrNumber);
  if (row >= 0)
    launch(row);
  return row >= 0;
}

std::shared_ptr<const PhCueGridState> PhCueGridResource::state() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->state;
}
uint64_t PhCueGridResource::stateRevision() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->stateRevision;
}

std::unique_ptr<PhCueGridStage> PhCueGridResource::play() {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->isPlayed)
      return nullptr;
    _impl->isPlayed = true;
    _impl->asked.clear();
  }
  return std::make_unique<PhCueGridStage>(shared_from_this());
}

PhCueGridStage::PhCueGridStage(std::shared_ptr<PhCueGridResource> grid)
    : _grid(std::move(grid)) {}

PhCueGridStage::~PhCueGridStage() {
  auto &impl = *_grid->_impl;
  std::lock_guard lock(impl.mutex);
  impl.isPlayed = false;
  impl.asked.clear();
  impl.show({});
}

std::vector<PhCueGridStage::Request> PhCueGridStage::take() {
  auto &impl = *_grid->_impl;
  std::lock_guard lock(impl.mutex);
  std::vector<Request> taken(impl.asked.begin(), impl.asked.end());
  impl.asked.clear();
  return taken;
}

void PhCueGridStage::show(PhCueGridState state) {
  auto &impl = *_grid->_impl;
  std::lock_guard lock(impl.mutex);
  impl.show(std::move(state));
}

PH_REGISTRATION {
  using R = PhCueGridResource;
  PhType<R>("CueGridResource")
      .module("Resource")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Category, "Control")
      .typeMeta(PhMeta::AssetIcon, "grid-dots")
      .typeMeta(PhMeta::AssetEditor, "cueGrid")
      .typeMeta(PhMeta::Label, "Cue Grid")
      .typeMeta(PhMeta::Description,
                "What a show can go to next: tracks across, each playing one "
                "thing at a time, and rows of what starts together, on the "
                "beat of the music. Played by a Cue Grid node.")
      .property("cues", &R::cues, &R::setCues)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "{tracks: [{name, quantize}], rows: [{name, tempo, after, then, "
            "cells: [{track, kind, name, target, from, keepsPlace, snapshot, "
            "duration, after, then}]}]}. A cell's track is a name or a number "
            "from 1, its kind play, recall or stop, and its target the id of a "
            "player or a layer. `then` is next, previous, first, last, any, "
            "other, again, stop or a row's name, or several with how likely "
            "each is: \"next:3, any\"; it comes `after` a length such as \"4 "
            "bars\", or when the cell is over.")
      .property("quantize", &R::quantize, &R::setQuantize)
      .meta(PhMeta::OptionsMethod, "quantizeOptions")
      .meta(PhMeta::Description,
            "The line of the music a cell or a row waits for. Empty is at "
            "once.")
      .method("quantizeOptions", &R::quantizeOptions)
      .meta(PhMeta::ReadOnly)
      .property("startsMusic", &R::startsMusic, &R::setStartsMusic)
      .meta(PhMeta::Description,
            "Music that stands begins, from its beginning, with the first "
            "cell or row that starts.")
      .property("snapshots", &R::snapshots, &R::setSnapshots)
      .meta(PhMeta::Description, "The Snapshots asset its cells recall from.")
      .property("seed", &R::seed, &R::setSeed)
      .meta(PhMeta::Description,
            "What is left to chance comes out the same with the same number.")
      .method("rowOptions", &R::rowOptions)
      .meta(PhMeta::ReadOnly)
      .method("launchRow", &R::launchRow)
      .params({"row"})
      .meta(PhMeta::Description,
            "Start a row, by its name or its number from 1, while a Cue Grid "
            "node plays the grid. False when there is none.")
      .method("launchNext", &R::launchNext)
      .meta(PhMeta::Description, "Start the row after the one that plays.")
      .method("stopAll", &R::stopAll)
      .meta(PhMeta::Description, "Stop every track, on the line it waits for.");
}
