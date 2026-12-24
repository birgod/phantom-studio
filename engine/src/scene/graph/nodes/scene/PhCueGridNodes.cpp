#include "scene/graph/nodes/scene/PhCueGridNodes.hpp"

#include "core/PhObjectMeta.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphTriggerState.hpp"
#include "graph/PhGraphValue.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhCueGridResource.hpp"
#include "scene/PhCueGridPlayer.hpp"

#include <algorithm>
#include <deque>

namespace {

void say(PhGraphNode &node, const char *pin, const PhVariant &value) {
  if (auto *output = node.findOutput(pin); !(output->value() == value))
    output->setValue(value);
}

std::string nameOf(const PhCueLayout &layout, int row) {
  return row >= 0 && row < static_cast<int>(layout.rows.size())
             ? layout.rows[static_cast<size_t>(row)].name
             : std::string();
}

} // namespace

// --- Cue Grid ----------------------------------------------------------------

struct PhCueGridNode::Impl {
  explicit Impl(const PhObject &owner) : player(owner) {}

  PhRef<PhCueGridResource> grid;
  PhCueGridPlayer player;
  bool started = false;

  PhGraphTriggerState launch;
  PhGraphTriggerState next;
  PhGraphTriggerState stop;
  PhGraphTriggerState stopAll;
  std::string error;
  std::deque<int> began; // rows still to be told of

  void begin() {
    began.clear();
    error.clear();
    player.end();
    const auto asset = grid.shared();
    if (started && asset && !player.begin(asset))
      error = "another Cue Grid node plays it already";
  }
};

PhCueGridNode::PhCueGridNode() : _impl(std::make_unique<Impl>(*this)) {
  setName("Cue Grid");
  // Every frame: a cell is pressed elsewhere, and nothing here says so.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("launch");
  addExecInput("next");
  addExecInput("stop");
  addExecInput("stopAll");
  addInput("row", "any");
  addInput("track", "any");
  addOutput("number", "number");
  addOutput("name", "string");
  addOutput("waiting", "bool");
  addOutput("progress", "number");
  addOutput("upcoming", "string");
  addOutput("error", "string");
  addExecOutput("started");
}

PhCueGridNode::~PhCueGridNode() = default;

PhRef<PhCueGridResource> PhCueGridNode::grid() const { return _impl->grid; }
void PhCueGridNode::setGrid(PhRef<PhCueGridResource> grid) {
  if (_impl->grid.get() == grid.get())
    return;
  _impl->grid = std::move(grid);
  _impl->begin();
  notifyPropertyChanged("grid");
}

void PhCueGridNode::onStart() {
  PhGraphNode::onStart();
  _impl->started = true;
  _impl->launch.reset();
  _impl->next.reset();
  _impl->stop.reset();
  _impl->stopAll.reset();
  _impl->begin();
}

void PhCueGridNode::onStop() {
  _impl->started = false;
  _impl->player.end();
  PhGraphNode::onStop();
}

bool PhCueGridNode::needsGraphTick() const { return _impl->player.isPlaying(); }

std::string PhCueGridNode::failureMessage() const {
  return !_impl->error.empty() ? _impl->error : _impl->player.error();
}

void PhCueGridNode::process() {
  const bool launch = _impl->launch.detect(findInput("launch")->value());
  const bool next = _impl->next.detect(findInput("next")->value());
  const bool stop = _impl->stop.detect(findInput("stop")->value());
  const bool stopAll = _impl->stopAll.detect(findInput("stopAll")->value());
  const auto grid = _impl->grid.shared();
  auto *owner = graph();
  if (!grid || !owner || !_impl->player.isPlaying()) {
    say(*this, "error",
        PhVariant(grid ? _impl->error : "No grid: choose a Cue Grid asset."));
    return;
  }

  const auto layout = grid->layout();
  const PhVariant &row = findInput("row")->value();
  const PhVariant &track = findInput("track")->value();
  // Of what was asked last.
  if (launch || next || stop || stopAll)
    _impl->error.clear();
  const auto placeOf = [&](const PhVariant &value, bool isRow) {
    const int place = isRow ? layout->rowOf(value) : layout->trackOf(value);
    if (place < 0)
      _impl->error = std::string("there is no ") + (isRow ? "row " : "track ") +
                     phValueText(value);
    return place;
  };
  if (stopAll)
    grid->stopAll();
  if (stop)
    if (const int at = placeOf(track, false); at >= 0)
      grid->stopTrack(at);
  if (next)
    grid->launchNext();
  if (launch) {
    if (!track.isValid()) {
      if (const int at = placeOf(row, true); at >= 0)
        grid->launch(at);
    } else if (const int at = placeOf(track, false); at >= 0) {
      if (const int line = placeOf(row, true); line >= 0)
        grid->launchCell(at, line);
    }
  }

  for (const int began : _impl->player.step(owner->startMoment()))
    _impl->began.push_back(began);
  const auto state = grid->state();
  // One a step: two at once would be one pulse.
  int told = state->row;
  const bool isTold = !_impl->began.empty();
  if (isTold) {
    told = _impl->began.front();
    _impl->began.pop_front();
  }
  say(*this, "number", PhVariant(static_cast<double>(told + 1)));
  say(*this, "name", PhVariant(nameOf(*layout, told)));
  say(*this, "upcoming", PhVariant(nameOf(*layout, state->upcomingRow)));
  say(*this, "progress", PhVariant(std::max(0.0, state->rowProgress)));
  say(*this, "waiting",
      PhVariant(state->waitingRow >= 0 ||
                std::ranges::any_of(state->tracks, [](const auto &one) {
                  return one.waiting >= 0 || one.isStopping;
                })));
  say(*this, "error", PhVariant(failureMessage()));
  if (isTold)
    trigger("started");
}

// --- Cue Grid Row ------------------------------------------------------------

struct PhCueGridRowNode::Impl {
  PhRef<PhCueGridResource> grid;
  std::string row;
  uint32_t heard = 0;
};

PhCueGridRowNode::PhCueGridRowNode() : _impl(std::make_unique<Impl>()) {
  setName("Cue Grid Row");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("name", "string");
  addOutput("playing", "bool");
  addOutput("progress", "number");
  addExecOutput("started");
}

PhCueGridRowNode::~PhCueGridRowNode() = default;

PhRef<PhCueGridResource> PhCueGridRowNode::grid() const { return _impl->grid; }
void PhCueGridRowNode::setGrid(PhRef<PhCueGridResource> grid) {
  if (_impl->grid.get() == grid.get())
    return;
  _impl->grid = std::move(grid);
  if (const auto asset = _impl->grid.shared())
    _impl->heard = asset->state()->rowsBegun;
  notifyPropertyChanged("grid");
}

const std::string &PhCueGridRowNode::row() const { return _impl->row; }
void PhCueGridRowNode::setRow(const std::string &name) {
  if (_impl->row == name)
    return;
  _impl->row = name;
  notifyPropertyChanged("row");
}
std::string PhCueGridRowNode::rowOptions() const {
  const auto grid = _impl->grid.shared();
  return grid ? grid->rowOptions() : std::string();
}

void PhCueGridRowNode::onStart() {
  PhGraphNode::onStart();
  const auto grid = _impl->grid.shared();
  _impl->heard = grid ? grid->state()->rowsBegun : 0;
}

bool PhCueGridRowNode::needsGraphTick() const {
  return _impl->grid.get() != nullptr;
}

void PhCueGridRowNode::process() {
  const auto grid = _impl->grid.shared();
  if (!grid)
    return;
  const auto state = grid->state();
  const auto layout = grid->layout();
  const std::string name = nameOf(*layout, state->row);
  const bool isIt =
      state->row >= 0 && (_impl->row.empty() ||
                          layout->rowOf(PhVariant(_impl->row)) == state->row);
  say(*this, "name", PhVariant(name));
  say(*this, "playing", PhVariant(isIt));
  say(*this, "progress",
      PhVariant(isIt ? std::max(0.0, state->rowProgress) : 0.0));
  // It counts from nothing again when the grid is played anew.
  const bool began = state->rowsBegun != _impl->heard && state->rowsBegun != 0;
  _impl->heard = state->rowsBegun;
  if (began && isIt)
    trigger("started");
}

PH_REGISTRATION {
  using N = PhCueGridNode;
  PhType<N>("CueGridNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Scene")
      .typeMeta(PhMeta::Description,
                "Plays a Cue Grid while the graph plays: `launch` starts the "
                "row that `row` says, by its name or its number, on the next "
                "line of the music, or with `track` said as well only that "
                "cell. What is pressed on the grid starts too, and what a cell "
                "or a row is followed by comes by itself.")
      .property("grid", &N::grid, &N::setGrid)
      .meta(PhMeta::Description, "The Cue Grid asset.");

  using R = PhCueGridRowNode;
  PhType<R>("CueGridRowNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Scene")
      .typeMeta(PhMeta::Description,
                "Fires as a row of a Cue Grid begins, in whichever scene the "
                "grid is played.")
      .property("grid", &R::grid, &R::setGrid)
      .meta(PhMeta::Description, "The Cue Grid asset.")
      .property("row", &R::row, &R::setRow)
      .meta(PhMeta::OptionsMethod, "rowOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The row it fires for, by its name; any when empty.")
      .method("rowOptions", &R::rowOptions)
      .meta(PhMeta::ReadOnly);
}
