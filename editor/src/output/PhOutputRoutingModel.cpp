#include "PhOutputRoutingModel.hpp"
#include "PhEditor.hpp"
#include "PhSelectionModel.hpp"

#include <PhAddComponentCommand.hpp>
#include <PhCommandServer.hpp>
#include <PhDisplay.hpp>
#include <PhEngine.hpp>
#include <PhNode2d.hpp>
#include <PhOutputBindings.hpp>
#include <PhOutputScene.hpp>
#include <PhOutputServer.hpp>
#include <PhOutputSourceComponent2d.hpp>
#include <PhRef.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhScene.hpp>
#include <PhScene2d.hpp>
#include <PhSceneObjectDirectory.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhScreenComponent2d.hpp>
#include <PhTypeInfo.hpp>
#include <PhSettingsServer.hpp>
#include <PhVariant.hpp>

#include <QMenu>
#include <QCursor>
#include <algorithm>

namespace {

PhObject *findObjectById(PhScene &scene, const std::string &id) {
  return scene.findObjectById(id);
}

// The component of `typeName` on this node, as the directory sees it.
const PhSceneObjectDirectoryEntry *
componentOf(const PhSceneObjectDirectory &directory, const std::string &nodeId,
            const char *typeName) {
  for (const auto &entry : directory.objects)
    if (entry.parentId == nodeId && entry.typeName == typeName)
      return &entry;
  return nullptr;
}

QString stringProperty(const PhSceneObjectDirectoryEntry &entry,
                       const char *name) {
  auto it = entry.propertyValues.find(name);
  return it == entry.propertyValues.end()
             ? QString()
             : QString::fromStdString(it->second.toString());
}

// Where a screen lands on this machine, in words. Not knowing is a legitimate
// answer, and it is the common one: primary display, windowed.
QString describeBinding(const std::string &nodeId) {
  auto *bindings = PhSettingsServer::section<PhOutputBindings>();
  if (!bindings)
    return {};
  const PhOutputBinding binding = bindings->forOutput(nodeId);
  QString where = QObject::tr("Primary");
  if (!binding.displayName.empty())
    where = QString::fromStdString(binding.displayName);
  else if (binding.display != 0)
    where = QObject::tr("Display %1").arg(binding.display);
  return binding.fullscreen ? where + QObject::tr(" · fullscreen") : where;
}

} // namespace

PhOutputRoutingModel::PhOutputRoutingModel(QObject *parent)
    : QAbstractListModel(parent) {}

void PhOutputRoutingModel::setSceneServer(PhSceneServer *ss) {
  _ss = ss;
  refresh();
}

void PhOutputRoutingModel::setSelectionModel(PhSelectionModel *selection) {
  _selection = selection;
}

void PhOutputRoutingModel::setCommandServer(PhCommandServer *cs) { _cs = cs; }

int PhOutputRoutingModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : static_cast<int>(_rows.size());
}

QVariant PhOutputRoutingModel::data(const QModelIndex &index, int role) const {
  if (index.row() < 0 || index.row() >= static_cast<int>(_rows.size()))
    return {};
  const Row &row = _rows[static_cast<size_t>(index.row())];
  switch (role) {
  case KindRole:
    return row.kind;
  case NameRole:
    return row.name;
  case ObjectIdRole:
    return QString::fromStdString(row.objectId);
  case SceneIdRole:
    return QString::fromStdString(row.sceneId);
  case DetailRole:
    return row.detail;
  case StatusRole:
    return row.status;
  case RunningRole:
    return row.running;
  }
  return {};
}

QHash<int, QByteArray> PhOutputRoutingModel::roleNames() const {
  return {{KindRole, "kind"},     {NameRole, "name"},
          {ObjectIdRole, "objectId"}, {SceneIdRole, "sceneId"},
          {DetailRole, "detail"}, {StatusRole, "status"},
          {RunningRole, "running"}};
}

bool PhOutputRoutingModel::outputEnabled() const {
  auto *bindings = PhSettingsServer::section<PhOutputBindings>();
  return bindings ? bindings->outputEnabled : true;
}

void PhOutputRoutingModel::setOutputEnabled(bool enabled) {
  auto *bindings = PhSettingsServer::section<PhOutputBindings>();
  if (!bindings || bindings->outputEnabled == enabled)
    return;
  bindings->outputEnabled = enabled;
  syncOutputs();
  if (auto *server = PhEngine::getInstance().getSubsystem<PhSettingsServer>())
    server->saveScope(PhSettingsScope::User);
  emit outputStateChanged();
  refresh();
}

bool PhOutputRoutingModel::hasOutputScene() const {
  if (!_ss)
    return false;
  const auto infos = _ss->getSceneInfos();
  return std::any_of(infos.begin(), infos.end(), [](const PhSceneInfo &info) {
    return info.type == PhScene::SceneType::Output;
  });
}

QString PhOutputRoutingModel::summary() const {
  if (!hasOutputScene())
    return tr("No output scene open");
  int screens = 0;
  int live = 0;
  for (const auto &row : _rows)
    if (row.kind == QLatin1String("screen")) {
      ++screens;
      if (row.running)
        ++live;
    }
  if (screens == 0)
    return tr("No screens yet");
  return tr("%1 of %2 screens live").arg(live).arg(screens);
}

void PhOutputRoutingModel::refresh() {
  beginResetModel();
  _rows.clear();

  if (_ss) {
    // Which screens actually have a target open, so the panel can say what is
    // running rather than only what is written down.
    std::vector<std::string> liveCanvasIds;
    if (auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>())
      for (const auto &info : outputs->getOutputs())
        liveCanvasIds.push_back(info.canvasId);

    for (const auto &info : _ss->getSceneInfos()) {
      if (info.type != PhScene::SceneType::Output)
        continue;
      auto runtime = _ss->getRuntimeForSceneId(info.id);
      if (!runtime)
        continue;
      auto directory = runtime->latestObjectDirectory();
      if (!directory)
        continue;

      for (const auto &entry : directory->objects) {
        if (entry.typeName != "ScreenComponent2d" || entry.parentId.empty())
          continue;
        const auto *node = directory->findObject(entry.parentId);

        Row screen;
        screen.kind = QStringLiteral("screen");
        screen.name = node ? QString::fromStdString(node->name)
                           : QString::fromStdString(entry.parentId);
        screen.objectId = entry.parentId;
        screen.sceneId = info.id;
        screen.detail = stringProperty(entry, "targetType");
        if (const QString group = stringProperty(entry, "targetName");
            !group.isEmpty())
          screen.detail += QStringLiteral(" · ") + group;
        screen.status = describeBinding(entry.parentId);
        screen.running = std::find(liveCanvasIds.begin(), liveCanvasIds.end(),
                                   entry.parentId) != liveCanvasIds.end();
        _rows.push_back(std::move(screen));

        // Its sources, in the order they are drawn.
        for (const auto &child : directory->objects) {
          if (child.parentId != entry.parentId ||
              child.objectKind != PhSceneObjectKind::Node2d)
            continue;
          const auto *source = componentOf(*directory, child.id,
                                           "OutputSourceComponent2d");
          if (!source)
            continue;
          Row slice;
          slice.kind = QStringLiteral("source");
          slice.name = QString::fromStdString(child.name);
          slice.objectId = child.id;
          slice.sceneId = info.id;
          slice.detail = stringProperty(*source, "sourceDescription");
          if (slice.detail.isEmpty())
            slice.detail = tr("Nothing selected");
          _rows.push_back(std::move(slice));
        }
      }
    }
  }

  endResetModel();
  emit routingChanged();
  emit outputStateChanged();
}

void PhOutputRoutingModel::selectRow(int row) {
  if (!_selection || row < 0 || row >= static_cast<int>(_rows.size()))
    return;
  const Row &r = _rows[static_cast<size_t>(row)];
  _selection->selectObjectId(PhSelectionModel::Kind::Node2d, r.objectId,
                             r.sceneId);
}

std::vector<PhOutputRoutingModel::CanvasChoice>
PhOutputRoutingModel::canvasChoices() const {
  std::vector<CanvasChoice> choices;
  if (!_ss)
    return choices;
  for (const auto &info : _ss->getSceneInfos()) {
    // Content scenes only: a screen showing another screen would be a loop
    // waiting to happen, and it is never what anyone meant.
    if (info.type != PhScene::SceneType::Scene2D)
      continue;
    auto runtime = _ss->getRuntimeForSceneId(info.id);
    if (!runtime)
      continue;
    auto directory = runtime->latestObjectDirectory();
    if (!directory)
      continue;
    for (const auto &entry : directory->objects) {
      if (entry.typeName != "CanvasComponent2d" || entry.parentId.empty())
        continue;
      const auto *node = directory->findObject(entry.parentId);
      CanvasChoice choice;
      choice.scenePath = info.name;
      choice.canvasId = entry.parentId;
      choice.label = QString::fromStdString(info.name) + QStringLiteral(" / ") +
                     (node ? QString::fromStdString(node->name)
                           : QString::fromStdString(entry.parentId));
      choices.push_back(std::move(choice));
    }
  }
  return choices;
}

void PhOutputRoutingModel::setProperty(const std::string &sceneId,
                                       const std::string &objectId,
                                       const std::string &componentType,
                                       const std::string &name,
                                       const PhVariant &value) {
  if (!_ss)
    return;
  auto runtime = _ss->getRuntimeForSceneId(sceneId);
  if (!runtime)
    return;
  runtime->postPropertyEdit(
      0,
      [objectId, componentType, name,
       value](PhScene &scene) -> std::optional<PhScenePropertyEdit> {
        auto *node = dynamic_cast<PhNode2d *>(findObjectById(scene, objectId));
        if (!node)
          return std::nullopt;
        // The property lives on the component, but the row names the node --
        // which is what a person points at.
        for (auto *component : node->getAllComponents()) {
          auto *type = component ? component->getTypeInfo() : nullptr;
          if (!type || type->getName() != componentType)
            continue;
          return PhScenePropertyEdit{PhRef<PhObject>(component), name, value};
        }
        return std::nullopt;
      },
      _cs);
  syncOutputs();
  refresh();
}

void PhOutputRoutingModel::syncOutputs() {
  if (auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>())
    outputs->syncOutputs();
}

void PhOutputRoutingModel::addScreen() {
  if (!_ss)
    return;
  std::vector<PhSceneInfo> outputScenes;
  for (const auto &info : _ss->getSceneInfos())
    if (info.type == PhScene::SceneType::Output)
      outputScenes.push_back(info);
  if (outputScenes.empty())
    return;

  std::string sceneId = outputScenes.front().id;
  if (outputScenes.size() > 1) {
    QMenu menu;
    std::string chosen;
    for (const auto &info : outputScenes) {
      const std::string id = info.id;
      menu.addAction(QString::fromStdString(info.name),
                     [&chosen, id] { chosen = id; });
    }
    menu.exec(QCursor::pos());
    if (chosen.empty())
      return;
    sceneId = chosen;
  }

  auto runtime = _ss->getRuntimeForSceneId(sceneId);
  if (!runtime)
    return;
  runtime->runTaskSync([this](PhScene &scene) {
    auto *scene2d = dynamic_cast<PhScene2d *>(&scene);
    if (!scene2d)
      return;
    auto *node = scene2d->createNode("Screen");
    if (!node)
      return;
    node->setSize({1920.0f, 1080.0f});
    auto screen = std::make_shared<PhScreenComponent2d>();
    if (_cs)
      _cs->execute(
          std::make_unique<PhAddComponentCommand<PhNode2d>>(node, screen));
    else
      node->addComponent(std::move(screen));
  });
  syncOutputs();
  refresh();
}

void PhOutputRoutingModel::addSource(int row) {
  if (!_ss || row < 0 || row >= static_cast<int>(_rows.size()))
    return;
  const Row target = _rows[static_cast<size_t>(row)];
  // Sources hang off a screen; adding one from a source row means "another on
  // the same screen", which is what pointing at a sibling should mean.
  std::string screenId = target.objectId;
  if (target.kind == QLatin1String("source")) {
    for (int i = row; i >= 0; --i)
      if (_rows[static_cast<size_t>(i)].kind == QLatin1String("screen")) {
        screenId = _rows[static_cast<size_t>(i)].objectId;
        break;
      }
  }

  auto runtime = _ss->getRuntimeForSceneId(target.sceneId);
  if (!runtime)
    return;
  runtime->runTaskSync([this, screenId](PhScene &scene) {
    auto *screenNode =
        dynamic_cast<PhNode2d *>(findObjectById(scene, screenId));
    if (!screenNode)
      return;
    auto *node = screenNode->createChild("Source");
    if (!node)
      return;
    node->setSize(screenNode->size());
    auto source = std::make_shared<PhOutputSourceComponent2d>();
    auto renderer = std::make_shared<PhRendererComponent2d>();
    if (_cs) {
      _cs->execute(
          std::make_unique<PhAddComponentCommand<PhNode2d>>(node, source));
      _cs->execute(
          std::make_unique<PhAddComponentCommand<PhNode2d>>(node, renderer));
    } else {
      node->addComponent(std::move(source));
      node->addComponent(std::move(renderer));
    }
  });
  refresh();
}

void PhOutputRoutingModel::removeRow(int row) {
  if (!_ss || row < 0 || row >= static_cast<int>(_rows.size()))
    return;
  const Row target = _rows[static_cast<size_t>(row)];
  auto runtime = _ss->getRuntimeForSceneId(target.sceneId);
  if (!runtime)
    return;
  const std::string objectId = target.objectId;
  runtime->runTaskSync([objectId](PhScene &scene) {
    auto *scene2d = dynamic_cast<PhScene2d *>(&scene);
    auto *node = dynamic_cast<PhNode2d *>(findObjectById(scene, objectId));
    if (scene2d && node)
      scene2d->removeNodeSafe(node);
  });
  syncOutputs();
  refresh();
}

void PhOutputRoutingModel::showRowMenu(int row) {
  if (row < 0 || row >= static_cast<int>(_rows.size()))
    return;
  const bool isScreen =
      _rows[static_cast<size_t>(row)].kind == QLatin1String("screen");

  QMenu menu;
  if (isScreen) {
    menu.addAction(tr("Add Source"), [this, row] { addSource(row); });
    menu.addAction(tr("Target…"), [this, row] { showTargetMenu(row); });
    menu.addAction(tr("Display…"), [this, row] { showDisplayMenu(row); });
    menu.addSeparator();
    menu.addAction(tr("Remove Screen"), [this, row] { removeRow(row); });
  } else {
    menu.addAction(tr("Source…"), [this, row] { showSourceMenu(row); });
    menu.addAction(tr("Add Source"), [this, row] { addSource(row); });
    menu.addSeparator();
    menu.addAction(tr("Remove Source"), [this, row] { removeRow(row); });
  }
  menu.exec(QCursor::pos());
}

void PhOutputRoutingModel::showTargetMenu(int row) {
  if (row < 0 || row >= static_cast<int>(_rows.size()))
    return;
  const Row target = _rows[static_cast<size_t>(row)];
  if (target.kind != QLatin1String("screen"))
    return;

  auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>();
  if (!outputs)
    return;

  QMenu menu;
  for (const auto &info : outputs->getTargetTypes()) {
    const std::string type = info.type;
    menu.addAction(QString::fromStdString(info.displayName), [this, target,
                                                              type] {
      setProperty(target.sceneId, target.objectId, "ScreenComponent2d",
                  "targetType", PhVariant(type));
    });
  }
  if (!menu.isEmpty())
    menu.exec(QCursor::pos());
}

void PhOutputRoutingModel::showDisplayMenu(int row) {
  if (row < 0 || row >= static_cast<int>(_rows.size()))
    return;
  const Row target = _rows[static_cast<size_t>(row)];
  if (target.kind != QLatin1String("screen"))
    return;

  auto *bindings = PhSettingsServer::section<PhOutputBindings>();
  if (!bindings)
    return;

  const std::string nodeId = target.objectId;
  auto bind = [this, bindings, nodeId](uint32_t display,
                                       const std::string &displayName,
                                       bool fullscreen) {
    auto it = std::find_if(
        bindings->bindings.begin(), bindings->bindings.end(),
        [&](const PhOutputBinding &b) { return b.output == nodeId; });
    if (it == bindings->bindings.end()) {
      bindings->bindings.push_back(PhOutputBinding{});
      it = std::prev(bindings->bindings.end());
    }
    it->output = nodeId;
    it->display = display;
    it->displayName = displayName;
    it->fullscreen = fullscreen;
    syncOutputs();
    if (auto *server = PhEngine::getInstance().getSubsystem<PhSettingsServer>())
      server->saveScope(PhSettingsScope::User);
    refresh();
  };

  QMenu menu;
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  auto addItems = [&](QMenu *into, bool fullscreen) {
    for (const auto &d : displays) {
      const QString label = QString::fromStdString(d.name) +
                            QStringLiteral(" (%1×%2)").arg(d.width).arg(d.height) +
                            (d.primary ? tr(" — primary") : QString());
      // The screen's own name travels with its id: the id is only valid for
      // this run, so a restart could otherwise restore it onto another monitor.
      const uint32_t id = d.id;
      const std::string name = d.name;
      into->addAction(label,
                      [bind, id, name, fullscreen] { bind(id, name, fullscreen); });
    }
  };
  addItems(&menu, false);
  if (!displays.empty()) {
    QMenu *fs = menu.addMenu(tr("Fullscreen"));
    addItems(fs, true);
  }
  if (!menu.isEmpty())
    menu.exec(QCursor::pos());
}

void PhOutputRoutingModel::showSourceMenu(int row) {
  if (row < 0 || row >= static_cast<int>(_rows.size()))
    return;
  const Row target = _rows[static_cast<size_t>(row)];
  if (target.kind != QLatin1String("source"))
    return;

  QMenu menu;
  const auto choices = canvasChoices();
  for (const auto &choice : choices) {
    const std::string scenePath = choice.scenePath;
    const std::string canvasId = choice.canvasId;
    menu.addAction(choice.label, [this, target, scenePath, canvasId] {
      setProperty(target.sceneId, target.objectId, "OutputSourceComponent2d",
                  "sourceScene", PhVariant(scenePath));
      setProperty(target.sceneId, target.objectId, "OutputSourceComponent2d",
                  "sourceCanvas", PhVariant(canvasId));
    });
  }
  if (choices.empty())
    menu.addAction(tr("No content scene open"))->setEnabled(false);
  menu.addSeparator();
  menu.addAction(tr("Clear"), [this, target] {
    setProperty(target.sceneId, target.objectId, "OutputSourceComponent2d",
                "sourceCanvas", PhVariant(std::string()));
  });
  menu.exec(QCursor::pos());
}
