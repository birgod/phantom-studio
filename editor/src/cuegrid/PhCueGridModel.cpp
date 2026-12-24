#include "cuegrid/PhCueGridModel.hpp"

#include "PhEditor.hpp"
#include "cuegrid/PhCueGridEdits.hpp"
#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetServer.hpp>
#include <command/PhCommandServer.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <core/PhTransportProvider.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/control/PhCueGridResource.hpp>
#include <resource/control/PhSnapshotsResource.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhSwitcherLayerComponent.hpp>

#include <QEvent>
#include <QPointer>
#include <QWidget>
#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace {

constexpr int kStateMs = 33;
constexpr int kTargetsMs = 1000;

QString text(const std::string &value) { return QString::fromStdString(value); }

QString kindName(PhCueCellKind kind) {
  switch (kind) {
  case PhCueCellKind::Play:
    return QStringLiteral("play");
  case PhCueCellKind::Recall:
    return QStringLiteral("recall");
  case PhCueCellKind::Stop:
    return QStringLiteral("stop");
  case PhCueCellKind::Leave:
    break;
  }
  return QStringLiteral("leave");
}

PhCueCellKind kindOf(const QString &name) {
  for (const PhCueCellKind kind :
       {PhCueCellKind::Play, PhCueCellKind::Recall, PhCueCellKind::Stop})
    if (kindName(kind) == name)
      return kind;
  return PhCueCellKind::Leave;
}

double positive(const QVariant &value) {
  const double number = value.toDouble();
  return std::isfinite(number) ? std::max(0.0, number) : 0.0;
}

void setNext(PhCueNext &next, const QString &field, const std::string &value) {
  if (field == QLatin1String("after"))
    next.after = value;
  else if (field == QLatin1String("then"))
    next.then = value;
}

QVariantMap mapOf(const PhCueCell &cell) {
  return {{"kind", kindName(cell.kind)},     {"name", text(cell.name)},
          {"label", text(cell.label())},     {"target", text(cell.target)},
          {"from", text(cell.from)},         {"keepsPlace", cell.keepsPlace},
          {"snapshot", text(cell.snapshot)}, {"duration", cell.duration},
          {"after", text(cell.next.after)},  {"then", text(cell.next.then)}};
}

QString nameOf(const PhObject &object) {
  return text(object.name().empty() ? object.id() : object.name());
}

} // namespace

PhCueGridModel::PhCueGridModel(QObject *parent) : QObject(parent) {
  _timer.setInterval(kStateMs);
  connect(&_timer, &QTimer::timeout, this, &PhCueGridModel::refreshState);
  _targetsTimer.setInterval(kTargetsMs);
  connect(&_targetsTimer, &QTimer::timeout, this, [this] {
    if (hasGrid())
      refreshTargets();
  });
}

PhCueGridModel::~PhCueGridModel() { disconnectGrid(); }

void PhCueGridModel::disconnectGrid() {
  if (const auto grid = _grid.lock())
    grid->changed().disconnect(_connection);
  _connection = 0;
}

void PhCueGridModel::setGrid(const std::shared_ptr<PhCueGridResource> &grid) {
  if (grid && _grid.lock() == grid)
    return;
  disconnectGrid();
  _grid = grid;
  if (grid) {
    // From whichever thread changed it.
    QPointer<PhCueGridModel> guard(this);
    _connection = grid->changed().connect([guard](const auto &) {
      if (guard)
        QMetaObject::invokeMethod(
            guard,
            [guard] {
              if (guard)
                guard->refresh();
            },
            Qt::QueuedConnection);
    });
  }
  _shown = nullptr;
  _stateRevision = 0;
  refresh();
  refreshState();
  refreshTargets();
  emit gridShown();
}

bool PhCueGridModel::showAsset(const QString &path) {
  auto &assets = PhEditor::engine().getSubsystem<PhAssetServer>();
  auto &resources = PhEditor::engine().getSubsystem<PhResourceServer>();
  const PhAsset *asset = assets.findByPath(path.toStdString());
  if (!asset || !asset->isValid())
    return false;
  if (!resources.isCreated(asset->id))
    assets.openAsset(path.toStdString());
  auto grid = std::dynamic_pointer_cast<PhCueGridResource>(
      resources.findById(asset->id));
  if (!grid)
    return false;
  setGrid(grid);
  return true;
}

void PhCueGridModel::follow(QWidget *widget) {
  widget->installEventFilter(this);
  setActive(widget->isVisible());
}

bool PhCueGridModel::eventFilter(QObject *watched, QEvent *event) {
  if (event->type() == QEvent::Show)
    setActive(true);
  else if (event->type() == QEvent::Hide)
    setActive(false);
  return QObject::eventFilter(watched, event);
}

void PhCueGridModel::setActive(bool active) {
  if (active == _timer.isActive())
    return;
  if (!active) {
    _timer.stop();
    _targetsTimer.stop();
    return;
  }
  _timer.start();
  _targetsTimer.start();
  refresh();
  refreshState();
  refreshTargets();
}

void PhCueGridModel::refresh() {
  const auto grid = _grid.lock();
  if (grid && !grid->isLoaded())
    grid->load();
  QStringList snapshots;
  if (grid)
    if (const auto kept = grid->snapshots().shared())
      for (const std::string &name : kept->names())
        snapshots.push_back(text(name));
  if (snapshots != _snapshots) {
    _snapshots = snapshots;
    emit targetsChanged();
  }
  const auto layout =
      grid ? grid->layout() : std::make_shared<const PhCueLayout>();
  if (layout != _shown) {
    _shown = layout;
    _tracks.clear();
    _rows.clear();
    for (const PhCueTrack &track : layout->tracks)
      _tracks.push_back(QVariantMap{{"name", text(track.name)},
                                    {"quantize", text(track.quantize)}});
    for (const PhCueRow &row : layout->rows) {
      QVariantList cells;
      for (size_t track = 0; track < layout->tracks.size(); ++track)
        cells.push_back(
            mapOf(track < row.cells.size() ? row.cells[track] : PhCueCell{}));
      _rows.push_back(QVariantMap{{"name", text(row.name)},
                                  {"tempo", row.tempo},
                                  {"after", text(row.next.after)},
                                  {"then", text(row.next.then)},
                                  {"cells", cells}});
    }
  }
  // Its other properties as well.
  emit changed();
}

void PhCueGridModel::refreshState() {
  const auto grid = _grid.lock();
  if (!grid && !_isRunning && _playing.isEmpty())
    return;
  // An undo, or a script: whoever plays it goes by it at once, and so does
  // this.
  if (grid && grid->layout() != _shown)
    refresh();
  const uint64_t revision = grid ? grid->stateRevision() : 0;
  if (grid && revision == _stateRevision)
    return;
  _stateRevision = revision;
  const auto state =
      grid ? grid->state() : std::make_shared<const PhCueGridState>();
  _isRunning = state->isRunning;
  _playing.clear();
  for (const PhCueGridState::Track &track : state->tracks)
    _playing.push_back(QVariantMap{{"row", track.row},
                                   {"waiting", track.waiting},
                                   {"isStopping", track.isStopping},
                                   {"progress", track.progress},
                                   {"upcoming", track.upcoming},
                                   {"isReady", track.isReady},
                                   {"error", text(track.error)}});
  _playingRow = {{"row", state->row},
                 {"waiting", state->waitingRow},
                 {"progress", state->rowProgress},
                 {"upcoming", state->upcomingRow}};
  emit stateChanged();
}

QString PhCueGridModel::name() const {
  const auto grid = _grid.lock();
  return grid ? text(grid->name()) : QString();
}

QString PhCueGridModel::quantize() const {
  const auto grid = _grid.lock();
  return grid ? text(grid->quantize()) : QString();
}

QStringList PhCueGridModel::quantizeOptions() const {
  static const QStringList options = [] {
    const PhCueGridResource grid;
    return text(grid.quantizeOptions()).split('\n', Qt::SkipEmptyParts);
  }();
  return options;
}

bool PhCueGridModel::startsMusic() const {
  const auto grid = _grid.lock();
  return grid && grid->startsMusic();
}

void PhCueGridModel::set(const char *property, const PhVariant &value) {
  const auto grid = _grid.lock();
  if (!grid)
    return;
  auto command =
      std::make_unique<PhSetPropertyCommand>(grid.get(), property, value);
  if (_cs)
    _cs->execute(std::move(command));
  else
    command->execute();
  refresh();
}

void PhCueGridModel::setQuantize(const QString &quantize) {
  if (quantize != this->quantize())
    set("quantize", PhVariant(quantize.trimmed().toStdString()));
}

void PhCueGridModel::setStartsMusic(bool starts) {
  if (starts != startsMusic())
    set("startsMusic", PhVariant(starts));
}

// ── What is to play ─────────────────────────────────────────────────────────

void PhCueGridModel::launchCell(int track, int row) {
  if (const auto grid = _grid.lock())
    grid->launchCell(track, row);
}
void PhCueGridModel::launchRow(int row) {
  if (const auto grid = _grid.lock())
    grid->launch(row);
}
void PhCueGridModel::launchNext() {
  if (const auto grid = _grid.lock())
    grid->launchNext();
}
void PhCueGridModel::stopTrack(int track) {
  if (const auto grid = _grid.lock())
    grid->stopTrack(track);
}
void PhCueGridModel::stopAll() {
  if (const auto grid = _grid.lock())
    grid->stopAll();
}

// ── What there is ───────────────────────────────────────────────────────────

bool PhCueGridModel::edit(const std::function<bool(PhCueLayout &)> &edit) {
  const auto grid = _grid.lock();
  if (!grid)
    return false;
  // Of what is there now, which may be newer than what is shown.
  PhCueLayout next = *grid->layout();
  if (!edit(next))
    return false;
  set("cues", next.toValue());
  return true;
}

int PhCueGridModel::addTrack(int at) {
  int place = -1;
  edit([&](PhCueLayout &layout) {
    place = PhCueGridEdits::addTrack(layout, at);
    return true;
  });
  return place;
}

int PhCueGridModel::addRow(int at) {
  int place = -1;
  edit([&](PhCueLayout &layout) {
    place = PhCueGridEdits::addRow(layout, at);
    return true;
  });
  return place;
}

int PhCueGridModel::duplicateRow(int row) {
  int place = -1;
  edit([&](PhCueLayout &layout) {
    place = PhCueGridEdits::duplicateRow(layout, row);
    return place >= 0;
  });
  return place;
}

void PhCueGridModel::removeTrack(int track) {
  edit([&](PhCueLayout &layout) {
    return PhCueGridEdits::removeTrack(layout, track);
  });
}
void PhCueGridModel::removeRow(int row) {
  edit([&](PhCueLayout &layout) {
    return PhCueGridEdits::removeRow(layout, row);
  });
}
void PhCueGridModel::moveTrack(int from, int to) {
  edit([&](PhCueLayout &layout) {
    return PhCueGridEdits::moveTrack(layout, from, to);
  });
}
void PhCueGridModel::moveRow(int from, int to) {
  edit([&](PhCueLayout &layout) {
    return PhCueGridEdits::moveRow(layout, from, to);
  });
}

void PhCueGridModel::setTrack(int track, const QString &field,
                              const QVariant &value) {
  edit([&](PhCueLayout &layout) {
    if (track < 0 || track >= static_cast<int>(layout.tracks.size()))
      return false;
    const std::string typed = value.toString().trimmed().toStdString();
    if (field == QLatin1String("name"))
      return PhCueGridEdits::renameTrack(layout, track, typed);
    PhCueTrack &at = layout.tracks[static_cast<size_t>(track)];
    if (field != QLatin1String("quantize") || at.quantize == typed)
      return false;
    at.quantize = typed;
    return true;
  });
}

void PhCueGridModel::setRow(int row, const QString &field,
                            const QVariant &value) {
  edit([&](PhCueLayout &layout) {
    if (row < 0 || row >= static_cast<int>(layout.rows.size()))
      return false;
    const std::string typed = value.toString().trimmed().toStdString();
    if (field == QLatin1String("name"))
      return PhCueGridEdits::renameRow(layout, row, typed);
    PhCueRow &at = layout.rows[static_cast<size_t>(row)];
    const PhCueRow before = at;
    if (field == QLatin1String("tempo"))
      at.tempo = positive(value);
    else
      setNext(at.next, field, typed);
    return !(at == before);
  });
}

void PhCueGridModel::setCell(int track, int row, const QString &field,
                             const QVariant &value) {
  edit([&](PhCueLayout &layout) {
    const PhCueCell *at = PhCueGridEdits::cellAt(layout, track, row);
    if (!at)
      return false;
    PhCueCell cell = *at;
    const std::string typed = value.toString().trimmed().toStdString();
    if (field == QLatin1String("kind")) {
      cell.kind = kindOf(value.toString());
    } else if (field == QLatin1String("name")) {
      cell.name = typed;
    } else if (field == QLatin1String("target")) {
      // The name goes with what it was the name of.
      if (cell.name.empty() || text(cell.name) == targetName(text(cell.target)))
        cell.name = targetName(value.toString()).toStdString();
      cell.target = typed;
      if (cell.isEmpty())
        cell.kind = PhCueCellKind::Play;
    } else if (field == QLatin1String("snapshot")) {
      cell.snapshot = typed;
      if (cell.isEmpty())
        cell.kind = PhCueCellKind::Recall;
    } else if (field == QLatin1String("from")) {
      cell.from = typed;
    } else if (field == QLatin1String("keepsPlace")) {
      cell.keepsPlace = value.toBool();
    } else if (field == QLatin1String("duration")) {
      cell.duration = positive(value);
    } else {
      setNext(cell.next, field, typed);
    }
    // One that leaves the track as it is has nothing else to say.
    if (cell.isEmpty())
      cell = {};
    return PhCueGridEdits::setCell(layout, track, row, std::move(cell));
  });
}

void PhCueGridModel::clearCell(int track, int row) {
  edit([&](PhCueLayout &layout) {
    return PhCueGridEdits::setCell(layout, track, row, {});
  });
}

void PhCueGridModel::moveCell(int fromTrack, int fromRow, int toTrack,
                              int toRow, bool copy) {
  edit([&](PhCueLayout &layout) {
    return PhCueGridEdits::moveCell(layout, fromTrack, fromRow, toTrack, toRow,
                                    copy);
  });
}

void PhCueGridModel::placeTarget(int track, int row, const QString &target) {
  const QString name = targetName(target);
  if (name.isEmpty())
    return;
  edit([&](PhCueLayout &layout) {
    if (track < 0 || track >= static_cast<int>(layout.tracks.size()))
      track = PhCueGridEdits::addTrack(layout);
    if (row < 0 || row >= static_cast<int>(layout.rows.size()))
      row = PhCueGridEdits::addRow(layout);
    PhCueCell cell = *PhCueGridEdits::cellAt(layout, track, row);
    if (cell.name.empty() || cell.kind != PhCueCellKind::Play ||
        text(cell.name) == targetName(text(cell.target)))
      cell.name = name.toStdString();
    cell.kind = PhCueCellKind::Play;
    cell.target = target.toStdString();
    return PhCueGridEdits::setCell(layout, track, row, std::move(cell));
  });
}

// ── What a cell can play ────────────────────────────────────────────────────

QVariantList PhCueGridModel::targetsOf(PhScene &scene) {
  QVariantList targets;
  std::set<const PhObject *> listed;
  const auto list = [&](const PhObject &object, const QString &name) {
    if (listed.insert(&object).second)
      targets.push_back(QVariantMap{{"id", text(object.id())}, {"name", name}});
  };
  for (PhObject *object : scene.collectObjects()) {
    if (!object)
      continue;
    // A layer that a Switcher shows or does not.
    if (const auto *layer = dynamic_cast<PhLayer *>(object)) {
      const auto *parent = layer->parent();
      if (parent && parent->getComponent<PhSwitcherLayerComponent>())
        list(*layer, nameOf(*layer));
      continue;
    }
    if (!dynamic_cast<PhTransportProvider *>(object))
      continue;
    // A node stands for the first player on it; another is named itself.
    const PhObject *node = nullptr;
    bool isFirst = false;
    if (auto *component = dynamic_cast<PhLayerComponent *>(object)) {
      if (auto *layer = component->layer()) {
        node = layer;
        isFirst = dynamic_cast<PhObject *>(
                      layer->getComponent<PhTransportProvider>()) == object;
      }
    } else if (auto *component3d = dynamic_cast<PhComponent3d *>(object)) {
      if (auto *node3d = component3d->node()) {
        node = node3d;
        isFirst = dynamic_cast<PhObject *>(
                      node3d->getComponent<PhTransportProvider>()) == object;
      }
    }
    if (node && isFirst)
      list(*node, nameOf(*node));
    else if (node)
      list(*object, nameOf(*node) + QStringLiteral(" › ") + nameOf(*object));
    else
      list(*object, nameOf(*object));
  }
  return targets;
}

void PhCueGridModel::refreshTargets() {
  auto *scenes = PhEditor::engine().findSubsystem<PhSceneServer>();
  if (!scenes)
    return;
  std::set<std::string> open;
  for (const PhSceneInfo &info : scenes->sceneInfos()) {
    open.insert(info.id);
    const auto runtime = scenes->findRuntimeForSceneId(info.id);
    if (!runtime)
      continue;
    QPointer<PhCueGridModel> guard(this);
    runtime->postTask([guard, id = info.id](PhScene &scene) {
      QVariantList found = targetsOf(scene);
      if (guard)
        QMetaObject::invokeMethod(
            guard,
            [guard, id, found = std::move(found)] {
              if (!guard || guard->_found[id] == found)
                return;
              guard->_found[id] = found;
              guard->publishTargets();
            },
            Qt::QueuedConnection);
    });
    if (!runtime->isThreaded())
      runtime->flush();
  }
  if (std::erase_if(
          _found, [&](const auto &each) { return !open.contains(each.first); }))
    publishTargets();
}

void PhCueGridModel::publishTargets() {
  _targets.clear();
  for (const auto &[scene, found] : _found)
    _targets.append(found);
  std::ranges::stable_sort(_targets, [](const QVariant &a, const QVariant &b) {
    return QString::localeAwareCompare(a.toMap()["name"].toString(),
                                       b.toMap()["name"].toString()) < 0;
  });
  emit targetsChanged();
}

QString PhCueGridModel::targetName(const QString &id) const {
  for (const QVariant &target : _targets)
    if (const QVariantMap map = target.toMap(); map["id"].toString() == id)
      return map["name"].toString();
  return {};
}

QStringList PhCueGridModel::targetIds() const {
  QStringList ids;
  for (const QVariant &target : _targets)
    ids.push_back(target.toMap()["id"].toString());
  return ids;
}
