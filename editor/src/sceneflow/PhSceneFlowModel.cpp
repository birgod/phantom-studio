#include "sceneflow/PhSceneFlowModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <output/PhOutputServer.hpp>
#include <scene/PhSceneBoard.hpp>

#include <QVariantMap>
#include <algorithm>
#include <map>
#include <string>

namespace {

QString typeLabel(PhScene::SceneType type) {
  switch (type) {
  case PhScene::SceneType::Scene3D:
    return QStringLiteral("3D");
  case PhScene::SceneType::Scene2D:
    return QStringLiteral("2D");
  case PhScene::SceneType::SceneComposite:
    return QStringLiteral("Composite");
  case PhScene::SceneType::SceneGraph:
    return QStringLiteral("Graph");
  default:
    return QStringLiteral("Scene");
  }
}

// Columns from left to right in the order pictures flow: a scene sits one
// column right of the furthest scene it draws with. An edge closing a loop
// does not move anything -- the loop has no first scene to start from.
std::map<std::string, int>
columnsOf(const std::vector<PhSceneBoard::SceneEntry> &scenes,
          const std::vector<PhSceneDependency> &edges) {
  std::map<std::string, int> column;
  for (const auto &scene : scenes)
    column[scene.id] = 0;
  // Longest path by relaxation, stopped after as many rounds as there are
  // scenes: enough for any chain, and a bound a loop cannot run past.
  for (size_t round = 0; round < scenes.size(); ++round) {
    bool moved = false;
    for (const auto &edge : edges) {
      if (edge.inLoop)
        continue;
      auto up = column.find(edge.upstreamSceneId);
      auto down = column.find(edge.downstreamSceneId);
      if (up == column.end() || down == column.end())
        continue;
      if (down->second < up->second + 1) {
        down->second = up->second + 1;
        moved = true;
      }
    }
    if (!moved)
      break;
  }
  return column;
}

} // namespace

PhSceneFlowModel::PhSceneFlowModel(QObject *parent) : QObject(parent) {
  _timer.setInterval(500);
  connect(&_timer, &QTimer::timeout, this, &PhSceneFlowModel::refresh);
  _timer.start();
}

void PhSceneFlowModel::resetStats() {
  PhEditor::engine().getSubsystem<PhOutputServer>().resetOutputStats();
  refresh();
}

QVariantList PhSceneFlowModel::outputRows() {
  const auto scenes = PhSceneBoard::scenes();
  const auto nameOf = [&](const std::string &id) {
    for (const auto &scene : scenes)
      if (scene.id == id && !scene.name.empty())
        return QString::fromStdString(scene.name);
    return QString::fromStdString(id);
  };
  QVariantList rows;
  auto &outputs = PhEditor::engine().getSubsystem<PhOutputServer>();
  for (const auto &stats : outputs.outputStats()) {
    // "Show / Program": the scene and the canvas that goes out.
    QString canvas = QString::fromStdString(stats.canvasId);
    for (const auto &scene : scenes)
      if (scene.id == stats.sceneId && scene.directory)
        if (const auto *entry = scene.directory->findObject(stats.canvasId))
          canvas = QString::fromStdString(entry->name);
    rows.append(QVariantMap{
        {"label", nameOf(stats.sceneId) + " / " + canvas},
        {"origin",
         stats.originSceneId.empty() ? QString() : nameOf(stats.originSceneId)},
        {"framesShown", static_cast<qulonglong>(stats.framesShown)},
        {"latencyAvg", stats.latencyAvgMs},
        {"latencyMax", stats.latencyMaxMs},
        {"handoverAvg", stats.handoverAvgMs},
        {"repeated", static_cast<qulonglong>(stats.repeatedFrames)},
        {"skipped", static_cast<qulonglong>(stats.skippedFrames)},
        {"dropped", static_cast<qulonglong>(stats.droppedFrames)},
        {"intervalAvg", stats.intervalAvgMs},
        {"jitter", stats.intervalJitterMs},
        {"intervalMax", stats.intervalMaxMs},
        {"retried", static_cast<qulonglong>(stats.retriedPresents)},
    });
  }
  return rows;
}

void PhSceneFlowModel::refresh() {
  const auto scenes = PhSceneBoard::scenes();
  const auto dependencies = PhSceneBoard::dependencies();
  const auto columns = columnsOf(scenes, dependencies);

  std::map<std::string, QString> names;
  for (const auto &scene : scenes)
    names[scene.id] =
        QString::fromStdString(scene.name.empty() ? scene.id : scene.name);
  const auto nameOf = [&](const std::string &id) {
    auto it = names.find(id);
    return it != names.end() ? it->second : QString::fromStdString(id);
  };

  QVariantList sceneRows;
  int columnCount = 0;
  std::map<int, int> rowsUsed;
  // Scenes in a stable order (by name) so their rows do not shuffle.
  auto ordered = scenes;
  std::sort(ordered.begin(), ordered.end(),
            [](const auto &a, const auto &b) { return a.name < b.name; });
  for (const auto &scene : ordered) {
    const int column = columns.at(scene.id);
    columnCount = std::max(columnCount, column + 1);
    sceneRows.append(QVariantMap{
        {"id", QString::fromStdString(scene.id)},
        {"name", nameOf(scene.id)},
        {"type", typeLabel(scene.type)},
        {"fps", static_cast<double>(scene.targetFps)},
        {"waitForSources", scene.waitForSources},
        {"column", column},
        {"row", rowsUsed[column]++},
    });
  }

  QVariantList edgeRows;
  for (const auto &edge : dependencies)
    edgeRows.append(QVariantMap{
        {"from", QString::fromStdString(edge.upstreamSceneId)},
        {"to", QString::fromStdString(edge.downstreamSceneId)},
        {"kind", edge.kind == PhSceneDependencyKind::CameraFeed
                     ? QStringLiteral("Camera")
                 : edge.kind == PhSceneDependencyKind::Timeline
                     ? QStringLiteral("Timeline")
                 : edge.kind == PhSceneDependencyKind::Program
                     ? QStringLiteral("Program")
                 : edge.kind == PhSceneDependencyKind::Wire
                     ? QStringLiteral("Wire")
                     : QStringLiteral("Render Texture")},
        {"via", QString::fromStdString(edge.viaName)},
        {"wait", edge.policy == PhSceneSyncPolicy::Wait},
        {"reason", QString::fromStdString(edge.latestReason)},
        {"inLoop", edge.inLoop},
    });

  QVariantList outputs = outputRows();
  if (sceneRows == _scenes && edgeRows == _edges && outputs == _outputs &&
      columnCount == _columns)
    return;
  _scenes = std::move(sceneRows);
  _edges = std::move(edgeRows);
  _outputs = std::move(outputs);
  _columns = columnCount;
  emit changed();
}
