#include "statusbar/PhStatusBarModel.hpp"

#include "PhEditor.hpp"
#include "log/PhLogPanelModel.hpp"
#include "statusbar/PhStatusBarSettings.hpp"
#include <PhEngine.hpp>
#include <core/PhActivity.hpp>
#include <gpu/PhGpuMemory.hpp>
#include <gpu/PhGpuMeter.hpp>
#include <os/PhMemory.hpp>
#include <output/PhOutputServer.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/PhSceneServer.hpp>
#include <settings/PhSettingsServer.hpp>

#include <QCursor>
#include <QFileInfo>
#include <QMenu>
#include <QWidget>
#include <utility>

namespace {

constexpr qint64 kMinuteMs = 60'000;
// The part of a frame a scene may take before it is said to be short of room.
constexpr float kTight = 0.8f;

// 60, 29.97.
QString rateText(float fps) {
  QString text = QString::number(fps, 'f', 2);
  while (text.endsWith('0'))
    text.chop(1);
  if (text.endsWith('.'))
    text.chop(1);
  return text;
}

QString bytesText(uint64_t bytes) {
  constexpr double kMb = 1024.0 * 1024.0;
  const double mb = static_cast<double>(bytes) / kMb;
  return mb < 1000.0 ? QStringLiteral("%1 MB").arg(mb, 0, 'f', 0)
                     : QStringLiteral("%1 GB").arg(mb / 1024.0, 0, 'f', 1);
}

// Scenes go by the path of their asset.
QString nameOf(const PhSceneInfo &scene) {
  return QFileInfo(QString::fromStdString(scene.name)).completeBaseName();
}

QString rateOf(const PhSceneInfo &scene) {
  const QString now = QString::number(scene.currentFps, 'f', 1);
  return scene.targetFps > 0.0f
             ? QStringLiteral("%1/%2 fps").arg(now, rateText(scene.targetFps))
             : QStringLiteral("%1 fps").arg(now);
}

// In slow motion, its physics being slower than it: "52% speed", or nothing.
QString slownessOf(const PhSceneInfo &scene) {
  return scene.speed < 0.9f ? PhStatusBarModel::tr("%1% speed")
                                  .arg(scene.speed * 100.0f, 0, 'f', 0)
                            : QString();
}

// Of its rate and its steps. ⚠️ One in slow motion is late by that alone, with
// nothing wrong with either.
int levelOf(const PhSceneInfo &scene) {
  const float room =
      scene.targetFps > 0.0f ? scene.stepMs * scene.targetFps / 1000.0f : 0.0f;
  const bool isSlow = scene.speed < 0.9f;
  if (isSlow ? room > 1.0f || scene.currentFps < scene.targetFps * 0.9f
             : scene.isLate)
    return 2;
  return room > kTight ? 1 : 0;
}

} // namespace

PhStatusBarModel::PhStatusBarModel(PhLogPanelModel *log, QObject *parent)
    : QObject(parent), _log(log) {
  _clock.start();
  _timer.setInterval(500);
  connect(&_timer, &QTimer::timeout, this, &PhStatusBarModel::refresh);
}

void PhStatusBarModel::setSceneId(const std::string &sceneId) {
  if (_sceneId == sceneId)
    return;
  _sceneId = sceneId;
  if (isActive())
    refresh();
}

void PhStatusBarModel::setActive(bool active) {
  if (active == isActive())
    return;
  if (!active) {
    _timer.stop();
    _gpuWatch.reset();
    return;
  }
  _timer.start();
  refresh();
}

void PhStatusBarModel::refresh() {
  Said said;
  const auto *settings = PhSettingsServer::section<PhStatusBarSettings>();
  const PhStatusBarSettings asked =
      settings ? *settings : PhStatusBarSettings{};
  said.shown = {{"problems", asked.showProblems},
                {"work", asked.showWork},
                {"scene", asked.showScene},
                {"outputs", asked.showOutputs},
                {"memory", asked.showMemory}};
  if (asked.showProblems && _log) {
    const QVariantMap last = _log->lastProblem();
    said.problems = {{"warnings", _log->warningCount()},
                     {"errors", _log->errorCount()},
                     {"message", last.value("message").toString()},
                     {"isError", last.value("isError").toBool()}};
  }
  if (asked.showWork)
    for (const PhActivity::Info &activity : PhActivity::current())
      said.work.append(QVariantMap{
          {"title", QString::fromStdString(activity.title)},
          {"percent",
           activity.part < 0.0 ? -1 : static_cast<int>(activity.part * 100)}});
  if (asked.showScene)
    readScenes(said);
  if (asked.showOutputs)
    readOutputs(said);
  if (!asked.showMemory) {
    _gpuWatch.reset();
  } else {
    if (!_gpuWatch && isActive())
      _gpuWatch = std::make_unique<PhGpuMeter::Watch>();
    const float load = PhGpuMeter::load();
    said.memory = {
        {"program", bytesText(PhMemory::usedByProcess())},
        {"gpu",
         bytesText(PhGpuMemory::textureBytes() + PhGpuMemory::bufferBytes())},
        {"load", load < 0.0f
                     ? QString()
                     : QStringLiteral("%1%").arg(load * 100.0f, 0, 'f', 0)}};
  }
  if (said == _said)
    return;
  _said = std::move(said);
  emit changed();
}

void PhStatusBarModel::readScenes(Said &said) const {
  const auto *scenes = PhEditor::engine().findSubsystem<PhSceneServer>();
  if (!scenes)
    return;
  for (const PhSceneInfo &scene : scenes->sceneInfos()) {
    const bool playing = scene.state == PhScene::SceneState::Running;
    const QString slowness = playing ? slownessOf(scene) : QString();
    if (scene.id != _sceneId) {
      if (playing && scene.isLate)
        said.lateScenes.append(QVariantMap{
            {"name", nameOf(scene)},
            {"rate", slowness.isEmpty() ? rateOf(scene) : slowness}});
      continue;
    }
    QString tip =
        scene.targetFps > 0.0f
            ? tr("%1: its rate, and what a frame takes of the %2 ms it has")
                  .arg(nameOf(scene))
                  .arg(1000.0f / scene.targetFps, 0, 'f', 1)
            : tr("%1: its rate, and what a frame takes").arg(nameOf(scene));
    if (!slowness.isEmpty())
      tip += tr("\nIt goes in slow motion: its physics takes longer to solve "
                "than a frame lasts");
    said.scene = {
        {"name", nameOf(scene)},
        {"playing", playing},
        {"rate", rateOf(scene)},
        {"step", QStringLiteral("%1 ms").arg(scene.stepMs, 0, 'f', 1)},
        {"slowness", slowness},
        {"level", levelOf(scene)},
        // Not the longest step: it is another one every time.
        {"tip", tip}};
  }
}

void PhStatusBarModel::readOutputs(Said &said) {
  const auto *server = PhEditor::engine().findSubsystem<PhOutputServer>();
  if (!server)
    return;
  const auto outputs = server->outputStats();
  qulonglong total = 0;
  for (const PhOutputStats &output : outputs)
    total += output.droppedFrames;
  const qulonglong dropped = _dropped.add(_clock.elapsed(), total);
  if (outputs.empty())
    return;
  said.outputs = {
      {"count", static_cast<int>(outputs.size())},
      {"dropped", dropped},
      {"tip", tr("Frames dropped in the last minute, while their scene "
                 "played; %1 since the statistics began")
                  .arg(total)}};
}

qulonglong PhStatusBarModel::LastMinute::add(qint64 nowMs, qulonglong total) {
  if (!_seen.empty() && total < _seen.back().second)
    _seen.clear();
  _seen.emplace_back(nowMs, total);
  // The one that says how it stood a minute ago stays.
  while (_seen.size() > 1 && _seen[1].first <= nowMs - kMinuteMs)
    _seen.pop_front();
  return total - _seen.front().second;
}

void PhStatusBarModel::showWorkMenu() {
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  for (const PhActivity::Info &activity : PhActivity::current()) {
    QString text = QString::fromStdString(activity.title);
    text.replace('&', QStringLiteral("&&"));
    if (activity.part >= 0.0)
      text +=
          QStringLiteral("  %1%").arg(static_cast<int>(activity.part * 100));
    menu->addAction(text)->setEnabled(false);
  }
  if (menu->isEmpty())
    menu->addAction(tr("Nothing goes on"))->setEnabled(false);
  menu->popup(QCursor::pos());
}

void PhStatusBarModel::showContextMenu() {
  auto *settings = PhSettingsServer::section<PhStatusBarSettings>();
  if (!settings)
    return;
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  const auto add = [this, menu, settings](const QString &title,
                                          bool PhStatusBarSettings::*shown,
                                          const char *property) {
    QAction *action = menu->addAction(title);
    action->setCheckable(true);
    action->setChecked(settings->*shown);
    connect(action, &QAction::toggled, this, [this, shown, property](bool on) {
      auto *live = PhSettingsServer::section<PhStatusBarSettings>();
      auto *server = PhEditor::engine().findSubsystem<PhSettingsServer>();
      if (!live || !server)
        return;
      live->*shown = on;
      server->notifyChanged(PhTypeRegistry::getType<PhStatusBarSettings>(),
                            property);
      server->saveScope(PhSettingsScope::User);
      if (isActive())
        refresh();
    });
  };
  add(tr("Warnings and Errors"), &PhStatusBarSettings::showProblems,
      "showProblems");
  add(tr("Background Work"), &PhStatusBarSettings::showWork, "showWork");
  add(tr("Scene"), &PhStatusBarSettings::showScene, "showScene");
  add(tr("Outputs"), &PhStatusBarSettings::showOutputs, "showOutputs");
  add(tr("Memory and GPU"), &PhStatusBarSettings::showMemory, "showMemory");
  menu->addSeparator();
  // Brought back from the Window menu.
  add(tr("Status Bar"), &PhStatusBarSettings::visible, "visible");
  menu->popup(QCursor::pos());
}
