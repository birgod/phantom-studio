#include "performance/PhPerformanceModel.hpp"

#include "PhEditor.hpp"
#include "common/PhSelectionModel.hpp"
#include <PhEngine.hpp>
#include <core/PhHostClock.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>

#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QWidget>
#include <algorithm>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace {

constexpr int64_t kSecondNs = 1'000'000'000;

// Where each part of a step goes: a color of the chart, or none.
struct PartKind {
  PhStepPart part;
  int color;
  const char *csv;
};
constexpr PartKind kPartKinds[] = {
    {PhStepPart::Update, 0, "update_ms"},
    {PhStepPart::Physics, 1, "physics_ms"},
    {PhStepPart::Content, 2, "content_ms"},
    {PhStepPart::Drawing, 3, "drawing_ms"},
    {PhStepPart::Views, 4, "views_ms"},
    {PhStepPart::Gpu, 5, "gpu_wait_ms"},
    {PhStepPart::Edits, 6, "edits_ms"},
    {PhStepPart::Rest, 6, "rest_ms"},
    {PhStepPart::Scenes, -1, "scenes_wait_ms"},
    {PhStepPart::Outputs, -1, "outputs_wait_ms"},
};
static_assert(std::size(kPartKinds) == kPhStepParts);

QString msText(double ms) {
  return QString::number(ms, 'f', ms < 10.0 ? 2 : 1);
}

// Three places are a microsecond, which is what there is to tell.
QString csvNumber(double value) { return QString::number(value, 'f', 3); }

QString csvText(QString text) {
  if (text.contains(',') || text.contains('"') || text.contains('\n'))
    return '"' + text.replace('"', "\"\"") + '"';
  return text;
}

QString nameOf(const PhSceneInfo &scene) {
  return QFileInfo(QString::fromStdString(scene.name)).completeBaseName();
}

} // namespace

PhPerformanceModel::PhPerformanceModel(PhSelectionModel *selection,
                                       QObject *parent)
    : QObject(parent), _selection(selection) {
  _timer.setInterval(200);
  connect(&_timer, &QTimer::timeout, this, &PhPerformanceModel::refresh);
}

PhPerformanceModel::~PhPerformanceModel() = default;

void PhPerformanceModel::follow(QWidget *widget) {
  widget->installEventFilter(this);
  setActive(widget->isVisible());
}

bool PhPerformanceModel::eventFilter(QObject *watched, QEvent *event) {
  if (event->type() == QEvent::Show)
    setActive(true);
  else if (event->type() == QEvent::Hide)
    setActive(false);
  return QObject::eventFilter(watched, event);
}

void PhPerformanceModel::setActive(bool active) {
  if (active == isActive())
    return;
  if (!active) {
    _timer.stop();
    _watch.reset();
    _gpuWatch.reset();
    return;
  }
  _watch = std::make_unique<PhStepProfile::Watch>();
  _gpuWatch = std::make_unique<PhGpuMeter::Watch>();
  _timer.start();
  refresh();
}

void PhPerformanceModel::setSceneId(const std::string &sceneId) {
  if (_activeSceneId == sceneId)
    return;
  _activeSceneId = sceneId;
  _chosenSceneId.clear();
  if (isActive())
    refresh();
}

std::string PhPerformanceModel::shownSceneId() const {
  return _chosenSceneId.empty() ? _activeSceneId : _chosenSceneId;
}

void PhPerformanceModel::chooseScene(int row) {
  if (row < 0 || row >= _scenes.size())
    return;
  _chosenSceneId = _scenes[row].toMap().value("id").toString().toStdString();
  refresh();
}

void PhPerformanceModel::setPaused(bool paused) {
  if (_paused == paused)
    return;
  _paused = paused;
  if (!paused)
    _picked = 0;
  describe();
  emit changed();
}

void PhPerformanceModel::setSortKey(const QString &key) {
  if (_sortKey == key)
    return;
  _sortKey = key;
  describe();
  emit changed();
}

void PhPerformanceModel::pickStep(qulonglong number) {
  _picked = number;
  _paused = number != 0;
  describe();
  emit changed();
}

void PhPerformanceModel::forgetScene() {
  _steps.clear();
  _costs.clear();
  _slow.clear();
  _labels.clear();
  _picked = 0;
  _paused = false;
}

void PhPerformanceModel::clear() {
  if (const auto *scenes = PhEditor::engine().findSubsystem<PhSceneServer>())
    if (const auto runtime = scenes->findRuntimeForSceneId(_readSceneId))
      runtime->profile().clear();
  forgetScene();
  refresh();
}

void PhPerformanceModel::refresh() {
  if (const std::string shown = shownSceneId(); shown != _readSceneId) {
    forgetScene();
    _readSceneId = shown;
  }
  _scenes.clear();
  _sceneRow = -1;
  _scenePaused = false;
  if (const auto *scenes = PhEditor::engine().findSubsystem<PhSceneServer>())
    for (const PhSceneInfo &scene : scenes->sceneInfos()) {
      if (!scene.hasRuntime)
        continue;
      if (scene.id == _readSceneId) {
        _sceneRow = static_cast<int>(_scenes.size());
        _scenePaused = scene.state == PhScene::SceneState::Paused;
      }
      _scenes.append(QVariantMap{{"id", QString::fromStdString(scene.id)},
                                 {"name", nameOf(scene)}});
    }
  if (!_paused)
    readScene();
  describe();
  emit changed();
}

void PhPerformanceModel::readScene() {
  const auto *scenes = PhEditor::engine().findSubsystem<PhSceneServer>();
  const auto runtime =
      scenes ? scenes->findRuntimeForSceneId(_readSceneId) : nullptr;
  if (!runtime) {
    forgetScene();
    return;
  }
  // The GPU's time comes in late: the last ones are read again.
  constexpr size_t kUnsettled = 30;
  _steps.resize(_steps.size() - std::min(kUnsettled, _steps.size()));
  const PhStepProfile &profile = runtime->profile();
  const auto fresh = profile.steps(_steps.empty() ? 0 : _steps.back().number);
  if (!fresh.empty() && !_steps.empty() &&
      fresh.front().number != _steps.back().number + 1)
    _steps.clear();
  _steps.insert(_steps.end(), fresh.begin(), fresh.end());
  while (_steps.size() > PhStepProfile::kSteps)
    _steps.pop_front();
  _costs = profile.costs();
  _slow = profile.slowSteps();
  readLabels();
}

// A component goes by its node's name: "Wall / Movie Player".
void PhPerformanceModel::readLabels() {
  const auto *scenes = PhEditor::engine().findSubsystem<PhSceneServer>();
  const auto runtime = scenes->findRuntimeForSceneId(_readSceneId);
  const auto directory = runtime ? runtime->latestObjectDirectory() : nullptr;
  if (!directory)
    return;
  // ⚠️ Not by findObject(): that says somebody looks at the object, and the
  // scene would keep its values up to date for it. Some hundred are looked for
  // among all there are, the nodes of the components after them.
  using Entry = PhSceneObjectDirectoryEntry;
  std::unordered_map<std::string_view, const Entry *> objects;
  const auto lookUp = [&] {
    for (const Entry &object : directory->objects)
      if (const auto wanted = objects.find(object.id); wanted != objects.end())
        wanted->second = &object;
  };
  for (const PhStepCost &cost : _costs)
    objects.try_emplace(cost.id);
  for (const PhSlowStep &slow : _slow)
    for (const PhStepCost &cost : slow.heaviest)
      objects.try_emplace(cost.id);
  if (objects.empty())
    return;
  lookUp();
  std::vector<std::string_view> nodes;
  for (const auto &[_, object] : objects)
    if (object && object->objectKind == PhSceneObjectKind::Component)
      nodes.push_back(object->parentId);
  for (const std::string_view node : nodes)
    objects.try_emplace(node);
  lookUp();
  const auto label = [&](const PhStepCost &cost) {
    const QString id = QString::fromStdString(cost.id);
    const Entry *object = objects.at(cost.id);
    if (!object)
      return; // as it was labelled before, if it was
    Label said{QString::fromStdString(object->name)};
    if (object->objectKind == PhSceneObjectKind::Component) {
      said.nodeId = object->parentId;
      if (const Entry *node = objects.at(object->parentId))
        said.name = QString::fromStdString(node->name);
    } else {
      said.nodeId = object->id;
      said.isGraphNode = object->objectKind == PhSceneObjectKind::GraphNode;
    }
    _labels.insert(id, std::move(said));
  };
  for (const PhStepCost &cost : _costs)
    label(cost);
  for (const PhSlowStep &slow : _slow)
    for (const PhStepCost &cost : slow.heaviest)
      label(cost);
}

PhPerformanceModel::Label
PhPerformanceModel::labelOf(const PhStepCost &cost) const {
  const auto known = _labels.find(QString::fromStdString(cost.id));
  return known != _labels.end()
             ? *known
             : Label{QString::fromStdString(cost.name), {}, false};
}

const PhStepRecord *PhPerformanceModel::findStep(qulonglong number) const {
  if (_steps.empty() || number < _steps.front().number ||
      number > _steps.back().number)
    return nullptr;
  return &_steps[number - _steps.front().number];
}

std::array<float, PhPerformanceModel::kColors>
PhPerformanceModel::colored(const PhStepRecord &step) {
  std::array<float, kColors> ms{};
  for (const PartKind &kind : kPartKinds)
    if (kind.color >= 0)
      ms[static_cast<size_t>(kind.color)] += step.ms(kind.part);
  return ms;
}

QString PhPerformanceModel::causeOf(const PhSlowStep &slow) const {
  static const QString kNames[] = {
      tr("updating"),          tr("physics"),        tr("taking content"),
      tr("drawing"),           tr("editor's views"), tr("waiting for the GPU"),
      tr("edits and the rest")};
  const auto ms = colored(slow.step);
  const auto most = std::ranges::max_element(ms) - ms.begin();
  const QString part =
      QStringLiteral("%1 %2 ms").arg(kNames[most], msText(ms[most]));
  // Named when it was a good part of it, and first: what follows is cut off
  // where there is no room.
  if (!slow.heaviest.empty() &&
      slow.heaviest.front().totalMs() > slow.step.stepMs * 0.25f)
    return tr("%1 · %2").arg(labelOf(slow.heaviest.front()).name, part);
  return part;
}

QString PhPerformanceModel::stepText(qulonglong number) const {
  const PhStepRecord *step = findStep(number);
  if (!step)
    return {};
  static const QString kNames[] = {tr("Update"),  tr("Physics"),
                                   tr("Content"), tr("Drawing"),
                                   tr("Views"),   tr("Waiting for the GPU"),
                                   tr("Other")};
  QString text = tr("Frame %1: %2 ms").arg(number).arg(msText(step->stepMs));
  if (step->frameMs > 0.0f)
    text += tr(" of %1").arg(msText(step->frameMs));
  const auto ms = colored(*step);
  for (size_t i = 0; i < ms.size(); ++i)
    if (ms[i] >= 0.05f)
      text += QStringLiteral("\n%1  %2 ms").arg(kNames[i], msText(ms[i]));
  if (step->gpuMs > 0.0f)
    text += tr("\nGPU  %1 ms").arg(msText(step->gpuMs));
  if (step->solveMs > 0.0f)
    text += tr("\nSolving the physics  %1 ms").arg(msText(step->solveMs));
  if (step->heldMs > 0.0f)
    text += tr("\nThe scene waited for the physics");
  return text;
}

void PhPerformanceModel::describe() {
  _summary.clear();
  _parts.clear();
  _costRows.clear();
  _slowRows.clear();

  // The one that is picked, or those of the last second.
  const PhSlowStep *slow = nullptr;
  std::vector<PhStepRecord> about;
  if (_picked != 0) {
    const auto known =
        std::ranges::find_if(_slow, [this](const PhSlowStep &each) {
          return each.step.number == _picked;
        });
    if (known != _slow.end())
      slow = &*known;
    if (const PhStepRecord *step = findStep(_picked))
      about.push_back(*step);
    else if (slow)
      about.push_back(slow->step);
  } else if (!_steps.empty() && _steps.back().isAlone) {
    about.push_back(_steps.back());
  } else if (!_steps.empty()) {
    const int64_t from = _steps.back().beganNs - kSecondNs;
    for (auto it = _steps.rbegin(); it != _steps.rend() && it->beganNs >= from;
         ++it)
      about.push_back(*it);
  }

  const auto count = static_cast<double>(about.size());
  double stepMs = 0.0, longestMs = 0.0, gpuMs = 0.0, frameMs = 0.0;
  double solveMs = 0.0, heldMs = 0.0;
  int solves = 0;
  std::array<double, kPhStepParts> partMs{};
  for (const PhStepRecord &step : about) {
    stepMs += step.stepMs / count;
    gpuMs += step.gpuMs / count;
    longestMs = std::max<double>(longestMs, step.stepMs);
    frameMs = step.frameMs;
    heldMs += step.heldMs;
    solveMs += step.solveMs;
    solves += step.solveMs > 0.0f ? 1 : 0;
    for (size_t i = 0; i < kPhStepParts; ++i)
      partMs[i] += step.partMs[i] / count;
  }
  if (!about.empty()) {
    const double full = frameMs > 0.0 ? frameMs : std::max(stepMs, 1e-3);
    const float load = PhGpuMeter::load();
    // Of one under way all this while: what the last took.
    if (solves > 0)
      solveMs /= solves;
    else if (heldMs > 0.0)
      for (const PhStepRecord &step : _steps)
        if (step.solveMs > 0.0f && step.number < about.front().number)
          solveMs = step.solveMs;
    // How fast the scene went, of the time from the first of them on.
    const double lastedMs =
        static_cast<double>(about.front().beganNs - about.back().beganNs) *
            1e-6 +
        full;
    const double speed = std::clamp(1.0 - heldMs / lastedMs, 0.0, 1.0);
    _summary = {
        {"step", msText(stepMs)},
        {"frame", frameMs > 0.0 ? msText(frameMs) : QString()},
        {"longest", msText(longestMs)},
        {"gpu", msText(gpuMs)},
        {"load", load < 0.0f || _picked != 0
                     ? QString()
                     : QStringLiteral("%1%").arg(load * 100.0f, 0, 'f', 0)},
        {"slow", static_cast<int>(std::ranges::count_if(
                     _steps, [](const auto &step) { return step.isSlow(); }))},
        {"alone", _picked == 0 && about.front().isAlone},
        {"held", _picked == 0 && _scenePaused},
        {"level", stepMs > full ? 2 : (stepMs > full * 0.8 ? 1 : 0)},
        {"solve", solveMs > 0.0 ? msText(solveMs) : QString()},
        // Of one frame there is no speed: it went on or did not.
        {"speed", _picked == 0 && heldMs > 0.0
                      ? QStringLiteral("%1%").arg(speed * 100.0, 0, 'f', 0)
                      : QString()},
        {"solveLevel",
         speed < 0.9 ? 2 : (heldMs > 0.0 || solveMs > full * 0.8 ? 1 : 0)}};

    const auto add = [&](const QString &name, const QString &tip, int color,
                         double ms) {
      _parts.append(QVariantMap{{"name", name},
                                {"tip", tip},
                                {"color", color},
                                {"ms", msText(ms)},
                                {"part", std::clamp(ms / full, 0.0, 1.0)}});
    };
    const auto ms = [&](PhStepPart part) {
      return partMs[static_cast<size_t>(part)];
    };
    add(tr("Update"),
        tr("Nodes, components, graphs, scripts and expressions of the scene"),
        0, ms(PhStepPart::Update));
    add(tr("Physics"),
        tr("Telling the physics how the scene stands and taking what it found. "
           "Solving has threads of its own and is not in it."),
        1, ms(PhStepPart::Physics));
    add(tr("Content"), tr("Taking the pictures of movies, cameras and streams"),
        2, ms(PhStepPart::Content));
    add(tr("Drawing"),
        tr("Putting together what goes out: canvases, outputs, the cameras "
           "other scenes show"),
        3, ms(PhStepPart::Drawing));
    add(tr("Views"),
        tr("Drawing the editor's own views of the scene. A show without the "
           "editor does not have them."),
        4, ms(PhStepPart::Views));
    add(tr("Waiting for the GPU"),
        tr("The GPU had not caught up, or another scene was at it"), 5,
        ms(PhStepPart::Gpu));
    add(tr("Other"),
        tr("Edits and events sent to the scene, and telling the editor how it "
           "stands"),
        6, ms(PhStepPart::Edits) + ms(PhStepPart::Rest));
    // Not in the time a step takes: on purpose.
    if (ms(PhStepPart::Scenes) >= 0.005)
      add(tr("Waited for other scenes"),
          tr("For the scenes whose pictures it shows; not part of the frame's "
             "time"),
          -1, ms(PhStepPart::Scenes));
    if (ms(PhStepPart::Outputs) >= 0.005)
      add(tr("Waited for the outputs"),
          tr("The outputs go before the editor's views; not part of the "
             "frame's time"),
          -1, ms(PhStepPart::Outputs));
    if (solveMs > 0.0)
      add(tr("Solving the physics"),
          tr("Goes on beside the frames and is not part of their time. The "
             "scene waits for it, in slow motion, when it takes longer than a "
             "frame."),
          -1, solveMs);

    std::vector<PhStepCost> costs;
    if (slow)
      costs = slow->heaviest;
    else if (_picked == 0)
      costs = _costs;
    std::ranges::stable_sort(costs, std::ranges::greater{},
                             [this](const PhStepCost &cost) {
                               if (_sortKey == "update")
                                 return cost.ms(PhStepWork::Update);
                               if (_sortKey == "content")
                                 return cost.ms(PhStepWork::Content);
                               if (_sortKey == "drawing")
                                 return cost.ms(PhStepWork::Drawing);
                               if (_sortKey == "longest")
                                 return cost.longestMs;
                               return cost.totalMs();
                             });
    for (const PhStepCost &cost : costs) {
      const Label label = labelOf(cost);
      _costRows.append(QVariantMap{
          {"id", QString::fromStdString(cost.id)},
          {"name", label.name},
          {"type", QString::fromStdString(cost.typeName)},
          {"update", msText(cost.ms(PhStepWork::Update))},
          {"content", msText(cost.ms(PhStepWork::Content))},
          {"drawing", msText(cost.ms(PhStepWork::Drawing))},
          {"total", msText(cost.totalMs())},
          {"longest", msText(cost.longestMs)},
          {"part", std::clamp(cost.totalMs() / full, 0.0, 1.0)},
          {"selectable", !label.nodeId.empty()},
      });
    }
  }

  // Of what holds still, as it was then.
  const int64_t now = (_paused || _scenePaused) && !_steps.empty()
                          ? _steps.back().beganNs
                          : PhHostClock::now();
  for (const PhSlowStep &each : _slow)
    _slowRows.append(QVariantMap{
        {"number", static_cast<qulonglong>(each.step.number)},
        {"ago", static_cast<int>(std::max<int64_t>(0, now - each.step.beganNs) /
                                 kSecondNs)},
        {"step", msText(each.step.stepMs)},
        {"gpu", msText(each.step.gpuMs)},
        {"cause", causeOf(each)},
    });
}

void PhPerformanceModel::selectObject(const QString &id) {
  const auto known = _labels.find(id);
  if (!_selection || known == _labels.end() || known->nodeId.empty())
    return;
  _selection->selectObjectId(known->isGraphNode
                                 ? PhSelectionModel::Kind::GraphNode
                                 : PhSelectionModel::Kind::Node,
                             known->nodeId, _readSceneId);
}

QString PhPerformanceModel::stepsCsv() const {
  QString text = QStringLiteral("step,time_s,frame_ms,step_ms,gpu_ms,slow");
  for (const PartKind &kind : kPartKinds)
    text += QStringLiteral(",") + kind.csv;
  text += ",physics_solve_ms,held_ms\n";
  for (const PhStepRecord &step : _steps) {
    const double at =
        static_cast<double>(step.beganNs - _steps.front().beganNs) * 1e-9;
    text += QStringList{QString::number(step.number), csvNumber(at),
                        csvNumber(step.frameMs),      csvNumber(step.stepMs),
                        csvNumber(step.gpuMs),        step.isSlow() ? "1" : "0"}
                .join(',');
    for (const PartKind &kind : kPartKinds)
      text += ',' + csvNumber(step.ms(kind.part));
    text += ',' + csvNumber(step.solveMs) + ',' + csvNumber(step.heldMs) + '\n';
  }
  return text;
}

QString PhPerformanceModel::costsCsv() const {
  QString text = QStringLiteral(
      "name,type,update_ms,content_ms,drawing_ms,total_ms,longest_ms,id\n");
  for (const PhStepCost &cost : _costs)
    text += QStringList{csvText(labelOf(cost).name),
                        csvText(QString::fromStdString(cost.typeName)),
                        csvNumber(cost.ms(PhStepWork::Update)),
                        csvNumber(cost.ms(PhStepWork::Content)),
                        csvNumber(cost.ms(PhStepWork::Drawing)),
                        csvNumber(cost.totalMs()),
                        csvNumber(cost.longestMs),
                        QString::fromStdString(cost.id)}
                .join(',') +
            '\n';
  return text;
}

void PhPerformanceModel::exportCsv(const QString &what) {
  // As it stands now, not as it does once a file is chosen.
  const bool steps = what == "steps";
  const QString text = steps ? stepsCsv() : costsCsv();
  const QString scene =
      _sceneRow >= 0 ? _scenes[_sceneRow].toMap().value("name").toString()
                     : tr("Scene");
  const QString name =
      QStringLiteral("%1 %2 %3.csv")
          .arg(scene, steps ? tr("frames") : tr("objects"),
               QDateTime::currentDateTime().toString("yyyy-MM-dd HH-mm-ss"));
  const QDir folder(
      QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
  const QString path = PhEditor::instance().pickPath(
      "save", tr("Export"), tr("CSV files (*.csv)"), folder.filePath(name));
  if (path.isEmpty())
    return;
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(text.toUtf8()) < 0 ||
      !file.commit())
    emit exportFailed(
        tr("Could not write %1: %2")
            .arg(QDir::toNativeSeparators(path), file.errorString()));
}
