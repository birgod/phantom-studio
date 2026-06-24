#include "PhOutputModel.hpp"
#include <PhDisplay.hpp>
#include <PhEngine.hpp>
#include <PhOutputServer.hpp>
#include <PhScene.hpp>
#include <PhSceneObjectDirectory.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <QCursor>
#include <QMenu>
#include <QTimer>
#include <QWidget>
#include <algorithm>
#include <memory>
#include <unordered_map>

namespace {
// A canvas the user can output: which scene it lives in, plus display names.
struct CanvasEntry {
  QString sceneId;
  QString sceneName;
  QString canvasId;
  QString canvasName;
};

bool isCanvasNode(const PhSceneObjectDirectory &dir,
                  const std::string &nodeId) {
  for (const auto *comp :
       dir.childObjects(nodeId, PhSceneObjectKind::Component2d, true))
    if (comp->typeName == "PhCanvasComponent2d")
      return true;
  return false;
}

// Asset path (scene registration name) for a runtime scene id.
QString assetPathForSceneId(const std::string &sceneId) {
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!scenes)
    return {};
  for (const auto &info : scenes->getSceneInfos())
    if (info.id == sceneId)
      return QString::fromStdString(info.name);
  return {};
}

// All canvases across open 2D scenes.
std::vector<CanvasEntry> collectCanvases() {
  std::vector<CanvasEntry> result;
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!scenes)
    return result;
  for (const auto &info : scenes->getSceneInfos()) {
    if (info.type != PhScene::SceneType::Scene2D)
      continue;
    auto runtime = scenes->getRuntimeForSceneId(info.id);
    if (!runtime)
      continue;
    auto dir = runtime->latestObjectDirectory();
    if (!dir)
      continue;
    for (const auto &obj : dir->objects) {
      if (obj.objectKind != PhSceneObjectKind::Node2d)
        continue;
      if (!isCanvasNode(*dir, obj.id))
        continue;
      result.push_back(
          {QString::fromStdString(info.id), QString::fromStdString(info.name),
           QString::fromStdString(obj.id), QString::fromStdString(obj.name)});
    }
  }
  return result;
}
} // namespace

PhOutputModel::PhOutputModel(QObject *parent) : QObject(parent) {
  // Outputs can self-remove (window closed); poll so the list stays current.
  _refreshTimer = new QTimer(this);
  _refreshTimer->setInterval(500);
  connect(_refreshTimer, &QTimer::timeout, this, &PhOutputModel::refresh);
  _refreshTimer->start();
  refresh();
}

void PhOutputModel::refresh() {
  auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>();
  if (!outputs)
    return;

  const std::vector<PhOutputInfo> live = outputs->getOutputs();

  // Drop descriptors of outputs that no longer exist (e.g. window closed).
  std::erase_if(_active, [&](const auto &pair) {
    return std::none_of(live.begin(), live.end(), [&](const PhOutputInfo &i) {
      return i.id == pair.first;
    });
  });

  // canvasId -> "scene / canvas" label for friendlier rows.
  std::unordered_map<std::string, QString> canvasLabels;
  for (const auto &c : collectCanvases())
    canvasLabels[c.canvasId.toStdString()] = c.sceneName + " / " + c.canvasName;

  QVariantList rows;
  for (const auto &info : live) {
    auto it = canvasLabels.find(info.canvasId);
    const QString canvas =
        it != canvasLabels.end() ? it->second : tr("(canvas)");
    QVariantMap row;
    row["id"] = static_cast<qulonglong>(info.id);
    row["label"] = canvas + "  —  " + QString::fromStdString(info.description);
    rows.push_back(row);
  }

  if (rows != _outputs) {
    _outputs = std::move(rows);
    emit outputsChanged();
  }
}

void PhOutputModel::showAddMenu() {
  auto *parentWidget = qobject_cast<QWidget *>(QObject::parent());
  auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>();
  QMenu menu(parentWidget);

  const std::vector<CanvasEntry> canvases = collectCanvases();
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  const std::vector<PhVideoSinkTypeInfo> sinkTypes =
      outputs ? outputs->getSinkTypes() : std::vector<PhVideoSinkTypeInfo>{};

  if (canvases.empty() || sinkTypes.empty()) {
    menu.addAction(tr("No canvas available"))->setEnabled(false);
    menu.exec(QCursor::pos());
    return;
  }

  for (const auto &c : canvases) {
    QMenu *canvasMenu = menu.addMenu(c.sceneName + " / " + c.canvasName);
    const QString sceneId = c.sceneId;
    const QString canvasId = c.canvasId;

    for (const auto &type : sinkTypes) {
      const QString sinkType = QString::fromStdString(type.type);
      // With a single sink type, list its targets directly under the canvas;
      // with several, group them under the sink's name.
      QMenu *host =
          sinkTypes.size() > 1
              ? canvasMenu->addMenu(QString::fromStdString(type.displayName))
              : canvasMenu;

      if (type.usesDisplay) {
        auto addDisplays = [&](QMenu *target, bool fullscreen) {
          for (const auto &d : displays) {
            const QString label =
                QString::fromStdString(d.name) +
                QString(" (%1×%2)").arg(d.width).arg(d.height) +
                (d.primary ? tr(" — primary") : QString());
            const quint32 displayId = d.id;
            target->addAction(
                label, this,
                [this, sceneId, canvasId, sinkType, displayId, fullscreen] {
                  addOutputFromMenu(sceneId, canvasId, sinkType, displayId,
                                    fullscreen);
                });
          }
        };
        addDisplays(host, false);
        if (!displays.empty())
          addDisplays(host->addMenu(tr("Fullscreen")), true);
      } else {
        host->addAction(QString::fromStdString(type.displayName), this,
                        [this, sceneId, canvasId, sinkType] {
                          addOutputFromMenu(sceneId, canvasId, sinkType, 0,
                                            false);
                        });
      }
    }
  }

  menu.exec(QCursor::pos());
}

void PhOutputModel::addOutputFromMenu(const QString &sceneId,
                                      const QString &canvasId,
                                      const QString &sinkType,
                                      quint32 displayId, bool fullscreen) {
  PhCanvasOutputState state;
  state.scene = assetPathForSceneId(sceneId.toStdString()).toStdString();
  state.canvasId = canvasId.toStdString();
  state.sink = sinkType.toStdString();
  state.display = displayId;
  state.fullscreen = fullscreen;
  if (state.scene.empty())
    return;
  createOutput(state);
  refresh();
}

uint64_t PhOutputModel::createOutput(const PhCanvasOutputState &state) {
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>();
  if (!scenes || !outputs)
    return 0;
  const std::string sceneId = scenes->getSceneId(state.scene);
  if (sceneId.empty())
    return 0;

  PhVideoSinkParams params;
  params.title = "Phantom Canvas Output";
  params.display = state.display;
  params.fullscreen = state.fullscreen;
  params.width = state.width;
  params.height = state.height;
  const uint64_t id =
      outputs->addOutput(sceneId, state.canvasId, state.sink, params);
  if (id != 0)
    _active.emplace_back(id, state);
  return id;
}

void PhOutputModel::removeOutput(quint64 id) {
  if (auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    outputs->removeOutput(id);
  refresh();
}

void PhOutputModel::clearAll() {
  if (auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    outputs->clear();
  _active.clear();
  refresh();
}

std::vector<PhCanvasOutputState> PhOutputModel::states() const {
  std::vector<PhCanvasOutputState> result;
  result.reserve(_active.size());
  for (const auto &[id, state] : _active)
    result.push_back(state);
  return result;
}

void PhOutputModel::restoreOutputs(
    const std::vector<PhCanvasOutputState> &states) {
  for (const auto &state : states)
    createOutput(state);
  refresh();
}
