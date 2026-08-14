#include "PhOutputModel.hpp"
#include <PhDisplay.hpp>
#include <PhEngine.hpp>
#include <PhOutputServer.hpp>
#include <PhOutputSettings.hpp>
#include <PhSettingsServer.hpp>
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
    if (comp->typeName == "CanvasComponent2d")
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

void PhOutputModel::beginEdit() { _editing = true; }

void PhOutputModel::endEdit() {
  _editing = false;
  commit(); // save the values the gesture pushed live
  refresh(); // resync rows to them
}

// The screen's own name, stored beside its id so the binding still means the
// same screen after a restart renumbers the display list.
static std::string displayNameOf(quint32 displayId) {
  if (displayId == 0)
    return {};
  for (const auto &d : PhDisplay::list())
    if (d.id == displayId)
      return d.name;
  return {};
}

// The project's outputs; null before the settings server is up.
static PhOutputSettings *outputSettings() {
  return PhSettingsServer::section<PhOutputSettings>();
}

static PhOutputConfig *findConfig(const QString &name) {
  auto *settings = outputSettings();
  if (!settings)
    return nullptr;
  const std::string key = name.toStdString();
  for (auto &c : settings->outputs)
    if (c.name == key)
      return &c;
  return nullptr;
}

void PhOutputModel::commit() {
  // The settings are the definition; the server reconciles the live outputs
  // against them.
  if (auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    outputs->syncFromSettings();
  // Writing the file on every tick of a slider drag would rewrite it a hundred
  // times a second, so a gesture pushes live and saves once at the end.
  if (_editing)
    return;
  if (auto *settings = PhEngine::getInstance().getSubsystem<PhSettingsServer>())
    settings->saveScope(PhSettingsScope::Project);
}

void PhOutputModel::refresh() {
  // A live edit gesture owns the rows; rebuilding the model now would destroy
  // the delegate being dragged and interrupt the edit.
  if (_editing)
    return;
  auto *settings = outputSettings();
  if (!settings)
    return;
  auto *server = PhEngine::getInstance().getSubsystem<PhOutputServer>();

  // Which configs currently have a live output, so a row can say whether it is
  // running or waiting for its scene.
  std::vector<std::string> boundCanvases;
  if (server)
    for (const auto &info : server->getOutputs())
      boundCanvases.push_back(info.canvasId);

  // canvasId -> "scene / canvas" label for friendlier rows.
  std::unordered_map<std::string, QString> canvasLabels;
  for (const auto &c : collectCanvases())
    canvasLabels[c.canvasId.toStdString()] = c.sceneName + " / " + c.canvasName;

  QVariantList rows;
  // Structural signature (names + labels + liveness): only a change here
  // warrants rebuilding the ListView. Value-only edits update rows silently so
  // the scroll position and per-row expansion survive.
  QString signature;
  for (const auto &config : settings->outputs) {
    const bool live = std::find(boundCanvases.begin(), boundCanvases.end(),
                                config.source.objectId) != boundCanvases.end();
    auto it = canvasLabels.find(config.source.objectId);
    const QString canvas = it != canvasLabels.end()
                               ? it->second
                               : QString::fromStdString(config.source.scene);

    QVariantMap row;
    const QString name = QString::fromStdString(config.name);
    row["id"] = name; // the key every edit uses
    row["name"] = name;
    row["label"] = canvas;
    row["live"] = live;
    row["enabled"] = config.enabled;
    row["status"] = !config.enabled ? tr("Disabled")
                    : live          ? tr("Running")
                                    : tr("Waiting for scene");
    signature += name + '|' + canvas + '|' +
                 QString::number(static_cast<int>(live)) + '|' +
                 QString::number(static_cast<int>(config.enabled)) + ';';
    row["cropX"] = config.layout.cropX;
    row["cropY"] = config.layout.cropY;
    row["cropW"] = config.layout.cropW;
    row["cropH"] = config.layout.cropH;
    row["dstX"] = config.layout.dstX;
    row["dstY"] = config.layout.dstY;
    row["dstW"] = config.layout.dstW;
    row["dstH"] = config.layout.dstH;
    row["blendL"] = config.layout.blend.widthL;
    row["blendR"] = config.layout.blend.widthR;
    row["blendT"] = config.layout.blend.widthT;
    row["blendB"] = config.layout.blend.widthB;
    row["blendGammaL"] = config.layout.blend.gammaL;
    row["blendGammaR"] = config.layout.blend.gammaR;
    row["blendGammaT"] = config.layout.blend.gammaT;
    row["blendGammaB"] = config.layout.blend.gammaB;
    rows.push_back(row);
  }

  // Grouped by target, for the mapping view. The grouping rule is the engine's
  // -- asking it rather than repeating it here is what keeps the picture and
  // the running outputs agreeing about which surface something lands on.
  QVariantList targets;
  auto *bindings = PhSettingsServer::section<PhOutputBindings>();
  std::vector<std::pair<QString, QVariantList>> grouped;
  std::unordered_map<std::string, QString> groupLabels;
  std::unordered_map<std::string, double> groupAspects;
  for (const auto &config : settings->outputs) {
    if (!config.enabled)
      continue;
    const PhOutputBinding binding =
        bindings ? bindings->forOutput(config.name) : PhOutputBinding{};
    const std::string key =
        server ? server->targetKeyFor(config, binding) : config.name;

    QVariantMap rect;
    rect["name"] = QString::fromStdString(config.name);
    rect["dstX"] = config.layout.dstX;
    rect["dstY"] = config.layout.dstY;
    rect["dstW"] = config.layout.dstW;
    rect["dstH"] = config.layout.dstH;
    rect["live"] = std::find(boundCanvases.begin(), boundCanvases.end(),
                             config.source.objectId) != boundCanvases.end();

    auto it = std::find_if(grouped.begin(), grouped.end(),
                           [&](const auto &g) {
                             return g.first == QString::fromStdString(key);
                           });
    if (it == grouped.end()) {
      grouped.emplace_back(QString::fromStdString(key), QVariantList{});
      it = std::prev(grouped.end());
      // What the surface is called, and how wide it is relative to its height:
      // a rect drawn on a 16:9 screen has to look like it will on the screen.
      QString label = QString::fromStdString(
          config.targetName.empty() ? config.name : config.targetName);
      double aspect = binding.height > 0
                          ? static_cast<double>(binding.width) / binding.height
                          : 16.0 / 9.0;
      for (const auto &d : PhDisplay::list())
        if (d.id == binding.display && binding.display != 0) {
          label = QString::fromStdString(d.name);
          if (d.height > 0)
            aspect = static_cast<double>(d.width) / d.height;
        }
      groupLabels[key] = label;
      groupAspects[key] = aspect;
    }
    it->second.push_back(rect);
  }
  for (const auto &[key, rects] : grouped) {
    QVariantMap target;
    target["key"] = key;
    target["label"] = groupLabels[key.toStdString()];
    target["aspect"] = groupAspects[key.toStdString()];
    target["rects"] = rects;
    targets.push_back(target);
    signature += "T" + key + '|' + QString::number(rects.size()) + ';';
  }
  _targets = std::move(targets);

  _outputs = std::move(rows); // keep values current for the next structural emit
  if (signature != _signature) {
    _signature = signature;
    emit outputsChanged();
  }
}

void PhOutputModel::showAddMenu() {
  auto *parentWidget = qobject_cast<QWidget *>(QObject::parent());
  auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>();
  QMenu menu(parentWidget);

  const std::vector<CanvasEntry> canvases = collectCanvases();
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  const std::vector<PhOutputTargetTypeInfo> sinkTypes =
      outputs ? outputs->getTargetTypes() : std::vector<PhOutputTargetTypeInfo>{};

  if (canvases.empty() || sinkTypes.empty()) {
    menu.addAction(tr("No canvas available"))->setEnabled(false);
    menu.exec(QCursor::pos());
    return;
  }

  for (const auto &c : canvases) {
    QMenu *canvasMenu = menu.addMenu(c.sceneName + " / " + c.canvasName);
    // The config names the scene by asset path: it has to survive the scene
    // being closed, and a runtime scene id does not.
    const QString scenePath = assetPathForSceneId(c.sceneId.toStdString());
    const QString canvasId = c.canvasId;
    const QString canvasName = c.canvasName;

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
                [this, scenePath, canvasId, canvasName, sinkType, displayId,
                 fullscreen] {
                  addOutputFromMenu(scenePath, canvasId, canvasName, sinkType,
                                    displayId, fullscreen);
                });
          }
        };
        addDisplays(host, false);
        if (!displays.empty())
          addDisplays(host->addMenu(tr("Fullscreen")), true);
      } else {
        host->addAction(
            QString::fromStdString(type.displayName), this,
            [this, scenePath, canvasId, canvasName, sinkType] {
              addOutputFromMenu(scenePath, canvasId, canvasName, sinkType, 0,
                                false);
            });
      }
    }
  }

  menu.exec(QCursor::pos());
}

void PhOutputModel::addOutputFromMenu(const QString &sceneAssetPath,
                                      const QString &canvasId,
                                      const QString &canvasName,
                                      const QString &targetType,
                                      quint32 displayId, bool fullscreen) {
  auto *settings = outputSettings();
  if (!settings || sceneAssetPath.isEmpty())
    return;

  // Unique, human-readable, and the key both settings files use.
  QString base = canvasName.isEmpty() ? tr("Output") : canvasName;
  QString name = base;
  for (int n = 2; findConfig(name); ++n)
    name = base + ' ' + QString::number(n);

  PhOutputConfig config;
  config.name = name.toStdString();
  config.targetType = targetType.toStdString();
  config.source.scene = sceneAssetPath.toStdString();
  config.source.objectId = canvasId.toStdString();
  settings->outputs.push_back(std::move(config));

  // Where it lands is this machine's business, so it goes in the other file.
  if (auto *bindings = PhSettingsServer::section<PhOutputBindings>()) {
    PhOutputBinding binding;
    binding.output = name.toStdString();
    binding.display = displayId;
    binding.displayName = displayNameOf(displayId);
    binding.fullscreen = fullscreen;
    bindings->bindings.push_back(binding);
    if (auto *server = PhEngine::getInstance().getSubsystem<PhSettingsServer>())
      server->saveScope(PhSettingsScope::User);
  }

  commit();
  refresh();
}

void PhOutputModel::removeOutput(const QString &name) {
  auto *settings = outputSettings();
  if (!settings)
    return;
  const std::string key = name.toStdString();
  std::erase_if(settings->outputs,
                [&](const PhOutputConfig &c) { return c.name == key; });
  if (auto *bindings = PhSettingsServer::section<PhOutputBindings>()) {
    std::erase_if(bindings->bindings,
                  [&](const PhOutputBinding &b) { return b.output == key; });
    if (auto *server = PhEngine::getInstance().getSubsystem<PhSettingsServer>())
      server->saveScope(PhSettingsScope::User);
  }
  commit();
  refresh();
}

void PhOutputModel::setCrop(const QString &name, double x, double y, double w,
                            double h) {
  if (auto *config = findConfig(name)) {
    config->layout.cropX = static_cast<float>(x);
    config->layout.cropY = static_cast<float>(y);
    config->layout.cropW = static_cast<float>(w);
    config->layout.cropH = static_cast<float>(h);
    commit();
  }
}

void PhOutputModel::setDstRect(const QString &name, double x, double y,
                               double w, double h) {
  if (auto *config = findConfig(name)) {
    config->layout.dstX = static_cast<float>(x);
    config->layout.dstY = static_cast<float>(y);
    config->layout.dstW = static_cast<float>(w);
    config->layout.dstH = static_cast<float>(h);
    commit();
  }
}

void PhOutputModel::setBlend(const QString &name, double l, double r, double t,
                             double b, double gl, double gr, double gt,
                             double gb) {
  if (auto *config = findConfig(name)) {
    PhEdgeBlend &blend = config->layout.blend;
    blend.widthL = static_cast<float>(l);
    blend.widthR = static_cast<float>(r);
    blend.widthT = static_cast<float>(t);
    blend.widthB = static_cast<float>(b);
    blend.gammaL = static_cast<float>(gl);
    blend.gammaR = static_cast<float>(gr);
    blend.gammaT = static_cast<float>(gt);
    blend.gammaB = static_cast<float>(gb);
    commit();
  }
}

void PhOutputModel::setEnabled(const QString &name, bool enabled) {
  if (auto *config = findConfig(name)) {
    config->enabled = enabled;
    commit();
    refresh();
  }
}
