#include "graph/PhGraphRunView.hpp"

#include "PhEditor.hpp"
#include "property/PhReflectedProperties.hpp"
#include <PhEngine.hpp>
#include <graph/run/PhGraphRunServer.hpp>

#include <QDateTime>
#include <QScopeGuard>
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace {

PhGraphRunServer *server() {
  return PhEditor::engine().findSubsystem<PhGraphRunServer>();
}

QString stateName(PhGraphRunState state) {
  switch (state) {
  case PhGraphRunState::Queued:
    return QStringLiteral("queued");
  case PhGraphRunState::Running:
    return QStringLiteral("running");
  case PhGraphRunState::Succeeded:
    return QStringLiteral("succeeded");
  case PhGraphRunState::Failed:
    return QStringLiteral("failed");
  case PhGraphRunState::Stopped:
    return QStringLiteral("stopped");
  case PhGraphRunState::NoOutput:
    return QStringLiteral("noOutput");
  }
  return {};
}

QString durationText(double seconds) {
  if (seconds < 0.0005)
    return QStringLiteral("0 ms");
  if (seconds < 1.0)
    return QStringLiteral("%1 ms").arg(seconds * 1000.0, 0, 'f', 0);
  if (seconds < 60.0)
    return QStringLiteral("%1 s").arg(seconds, 0, 'f', 1);
  return QStringLiteral("%1 min").arg(seconds / 60.0, 0, 'f', 1);
}

QVariantMap textsOf(const PhVariant &values) {
  QVariantMap texts;
  if (const auto object = values.getAs<std::map<std::string, PhVariant>>())
    for (const auto &[name, value] : *object)
      texts[QString::fromStdString(name)] = phPortValueText(value);
  return texts;
}

// "2/0" under "2" is 0; -1 when it is not under it, or is it.
int itemUnder(const std::string &item, const std::string &prefix) {
  std::string_view rest = item;
  if (!prefix.empty()) {
    if (!rest.starts_with(prefix + "/"))
      return -1;
    rest.remove_prefix(prefix.size() + 1);
  }
  return rest.empty() ? -1 : std::stoi(std::string(rest));
}

struct Looks {
  std::mutex mutex;
  std::unordered_map<std::string, PhGraphRunView::Looked> byGraph;
  std::atomic<uint64_t> count{0};
};
Looks &theLooks() {
  static Looks looks;
  return looks;
}

} // namespace

PhGraphRunView::Looked PhGraphRunView::lookedAt(const std::string &graphId) {
  Looks &looks = theLooks();
  std::lock_guard lock(looks.mutex);
  const auto found = looks.byGraph.find(graphId);
  return found == looks.byGraph.end() ? Looked{} : found->second;
}

uint64_t PhGraphRunView::looks() { return theLooks().count.load(); }

void PhGraphRunView::tell(const std::string &item) const {
  Looks &looks = theLooks();
  std::lock_guard lock(looks.mutex);
  Looked &looked = looks.byGraph[_graphId];
  if (looked.runId == _chosen && looked.item == item)
    return;
  looked = {_chosen, item};
  ++looks.count;
}

PhGraphRunView::PhGraphRunView(QObject *parent) : QObject(parent) {
  _sinceRead.start();
  _sinceAsked.start();
}

PhGraphRunView::~PhGraphRunView() = default;

void PhGraphRunView::setView(const std::string &graphId, bool isOneShot,
                             bool isModel, std::vector<std::string> inside) {
  const bool isOther =
      graphId != _graphId || isOneShot != _isOneShot || isModel != _isModel;
  if (!isOther && inside == _inside)
    return;
  if (isOther) {
    _graphId = graphId;
    _isOneShot = isOneShot;
    _isModel = isModel;
    _chosen.clear();
    _itemPath.clear();
  }
  // Going in and out keeps the items chosen on the way.
  const auto [was, is] = std::ranges::mismatch(_inside, inside);
  _itemPath.resize(
      std::min(_itemPath.size(), static_cast<size_t>(was - _inside.begin())));
  _itemPath.resize(inside.size(), -1);
  _inside = std::move(inside);
  if (isOther)
    read();
  else
    pickSteps();
  emit changed();
}

void PhGraphRunView::poll() {
  constexpr qint64 kReadsEvery = 200;      // ms, of one that is going on
  constexpr qint64 kInstancesEvery = 1000; // ms: they come and go seldom
  if (!available())
    return;
  if (_showsInstance)
    readInstance();
  const auto *runs = server();
  const bool isGoing = _shown.value("state").toString() == u"running";
  if (!runs || (runs->revision() == _revision &&
                (!isGoing || _sinceRead.elapsed() < kReadsEvery) &&
                (!_isModel || _sinceRead.elapsed() < kInstancesEvery)))
    return;
  const QVariantList was = _runs;
  const QVariantMap shown = _shown;
  read();
  if (_runs != was || _shown != shown || !_showsInstance)
    emit changed();
}

void PhGraphRunView::readInstance(bool now) {
  constexpr qint64 kAsksEvery = 200; // ms
  if (_asked.valid()) {
    if (_asked.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      return;
    const PhVariant values = _asked.get();
    // Another was chosen while it was asked.
    if (_askedFor != _chosen)
      return readInstance(true);
    _steps.clear();
    if (const auto nodes = values.getAs<std::map<std::string, PhVariant>>())
      for (const auto &[id, pins] : *nodes) {
        const auto sides = pins.getAs<std::map<std::string, PhVariant>>();
        if (!sides)
          continue;
        const auto side = [&](const char *name) {
          const auto found = sides->find(name);
          return found == sides->end() ? QVariantMap() : textsOf(found->second);
        };
        _steps[QString::fromStdString(id)] = QVariantMap{
            {"inputs", side("inputs")}, {"outputs", side("outputs")}};
      }
    emit changed();
  }
  if ((!now && _sinceAsked.elapsed() < kAsksEvery) || !server())
    return;
  _sinceAsked.restart();
  _askedFor = _chosen;
  _asked = std::async(std::launch::async, [id = _chosen] {
    auto *runs = server();
    return runs ? runs->getInstanceValues(id) : PhVariant();
  });
}

void PhGraphRunView::read() {
  constexpr size_t kMostListed = 100;
  _sinceRead.restart();
  const QVariantList was = std::exchange(_runs, {});
  const auto tellRuns = qScopeGuard([&] {
    if (_runs != was)
      emit runsChanged();
  });
  _shown.clear();
  _all.clear();
  const auto *runs = server();
  if (!runs || !available()) {
    pickSteps();
    return;
  }
  _revision = runs->revision();
  const auto infos = runs->getRuns(_graphId);
  const bool wasInstance = _showsInstance;
  _showsInstance = false;
  if (_isModel)
    for (const auto &instance : runs->getInstances(_graphId)) {
      const auto fields = instance.getAs<std::map<std::string, PhVariant>>();
      if (!fields)
        continue;
      const QVariantMap row{
          {"id", QString::fromStdString(fields->at("id").toString())},
          {"name", QString::fromStdString(fields->at("name").toString())},
          {"state", QStringLiteral("live")},
          {"isInstance", true}};
      if (row.value("id").toString().toStdString() == _chosen) {
        _showsInstance = true;
        _shown = row;
      }
      _runs.append(row);
    }
  if (!_showsInstance &&
      std::ranges::find(infos, _chosen, &PhGraphRunInfo::id) == infos.end())
    _chosen.clear();
  std::string shownId = _showsInstance ? std::string() : _chosen;
  if (shownId.empty() && !_showsInstance && !infos.empty())
    shownId = infos.front().id;
  for (const auto &info : infos) {
    if (_runs.size() >= static_cast<qsizetype>(kMostListed) &&
        info.id != shownId)
      continue;
    const QVariantMap run{
        {"id", QString::fromStdString(info.id)},
        {"state", stateName(info.state)},
        {"time", info.startedAt > 0.0
                     ? QDateTime::fromMSecsSinceEpoch(
                           static_cast<qint64>(info.startedAt * 1000.0))
                           .toString(QStringLiteral("HH:mm:ss"))
                     : tr("waiting")},
        {"duration", info.isOver() ? durationText(info.duration) : QString()},
        {"error", QString::fromStdString(info.error)},
        {"nodeName", QString::fromStdString(info.nodeName)},
        {"isCalled", !info.caller.empty()}};
    if (info.id == shownId)
      _shown = run;
    _runs.append(run);
  }
  if (shownId != _shownId) {
    _shownId = shownId;
    std::ranges::fill(_itemPath, -1);
  }
  if (_showsInstance) {
    // Its values come from asking it, not from a run.
    if (!wasInstance) {
      _steps.clear();
      _items.clear();
      _itemShown = -1;
      readInstance(true);
    }
    return;
  }
  if (!shownId.empty())
    _all = runs->getSteps(shownId);
  pickSteps();
}

void PhGraphRunView::pickSteps() {
  _steps.clear();
  _items.clear();
  _itemShown = -1;
  std::string prefix;
  for (size_t level = 0; level < _inside.size(); ++level) {
    std::map<int, bool> failedByItem;
    for (const auto &step : _all)
      if (const int item = itemUnder(step.item, prefix); item >= 0)
        failedByItem[item] =
            failedByItem[item] || step.state == PhGraphRunState::Failed;
    if (failedByItem.empty())
      return tell(prefix);
    int &shown = _itemPath[level];
    if (!failedByItem.contains(shown)) {
      const auto failed = std::ranges::find_if(
          failedByItem, [](const auto &item) { return item.second; });
      shown =
          (failed != failedByItem.end() ? failed : failedByItem.begin())->first;
    }
    if (level + 1 == _inside.size())
      for (const auto &[item, hasFailed] : failedByItem) {
        if (item == shown)
          _itemShown = static_cast<int>(_items.size());
        _items.append(QVariantMap{
            {"item", item},
            {"state", stateName(hasFailed ? PhGraphRunState::Failed
                                          : PhGraphRunState::Succeeded)}});
      }
    prefix += (prefix.empty() ? "" : "/") + std::to_string(shown);
  }
  tell(prefix);
  for (const auto &step : _all) {
    if (step.item != prefix)
      continue;
    QStringList fired;
    for (const auto &name : step.fired)
      fired.append(QString::fromStdString(name));
    QVariantList transitions;
    for (const auto &transition : step.transitions)
      transitions.append(
          QVariantMap{{"at", durationText(transition.at)},
                      {"from", QString::fromStdString(transition.from)},
                      {"to", QString::fromStdString(transition.to)},
                      {"via", QString::fromStdString(transition.via)}});
    _steps[QString::fromStdString(step.nodeId)] =
        QVariantMap{{"state", stateName(step.state)},
                    {"error", QString::fromStdString(step.error)},
                    {"duration", durationText(step.duration)},
                    {"runs", static_cast<qlonglong>(step.runs)},
                    {"attempts", static_cast<qlonglong>(step.attempts)},
                    {"inputs", textsOf(step.inputs)},
                    {"outputs", textsOf(step.outputs)},
                    {"fired", fired},
                    {"transitions", transitions}};
  }
}

QVariantMap PhGraphRunView::valuesOver(QVariantMap values,
                                       const QVariantList &nodes,
                                       const QVariantList &wires) const {
  if (_steps.isEmpty())
    return values;
  for (const auto &entry : nodes) {
    const QVariantMap node = entry.toMap();
    const QVariantMap step = _steps.value(node.value("id").toString()).toMap();
    if (step.isEmpty())
      continue;
    for (const auto *side : {"inputs", "outputs"}) {
      const QVariantMap texts = step.value(side).toMap();
      for (const auto &pin : node.value(side).toList()) {
        const QVariantMap port = pin.toMap();
        if (const auto text = texts.constFind(port.value("name").toString());
            text != texts.constEnd())
          values[port.value("id").toString()] = *text;
      }
    }
  }
  // A group does nothing itself: its inputs have what they are wired to.
  for (const auto &entry : wires) {
    const QVariantMap wire = entry.toMap();
    const QString to = wire.value("to").toString();
    if (const auto from = values.constFind(wire.value("from").toString());
        from != values.constEnd() && !values.contains(to))
      values[to] = QVariant(*from);
  }
  return values;
}

void PhGraphRunView::show(const QString &runId) {
  _chosen = runId.toStdString();
  read();
  emit changed();
}

void PhGraphRunView::followLatest() { show({}); }

void PhGraphRunView::showItem(int place) {
  if (_itemPath.empty() || place < 0 || place >= _items.size())
    return;
  _itemPath.back() = _items[place].toMap().value("item").toInt();
  pickSteps();
  emit changed();
}

void PhGraphRunView::stop(const QString &runId) {
  if (auto *runs = server())
    runs->stop(runId.toStdString());
}
