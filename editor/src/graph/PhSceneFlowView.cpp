#include "graph/PhSceneFlowView.hpp"

#include "PhEditor.hpp"
#include "sceneflow/PhSceneFlowModel.hpp"
#include <PhEngine.hpp>
#include <command/PhCommandServer.hpp>
#include <command/component/PhAddComponentCommand.hpp>
#include <command/component/PhRemoveComponentCommand.hpp>
#include <command/graph/PhAddGraphNodeCommand.hpp>
#include <command/graph/PhConnectGraphCommand.hpp>
#include <graph/PhContainerNode.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphPort.hpp>
#include <output/PhOutputServer.hpp>
#include <scene/PhCameraFeed.hpp>
#include <scene/PhSceneBoard.hpp>
#include <scene/PhSceneDirector.hpp>
#include <scene/PhScenePins.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCameraSourceLayerComponent.hpp>
#include <scene/composite/components/PhPlateSourceLayerComponent.hpp>
#include <scene/composite/components/PhSceneInputLayerComponent.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/states/PhFlowSceneNode.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>

namespace {

constexpr int kLookEveryMs = 200;
// How far apart the nodes it makes are put.
constexpr float kBetweenColumns = 420.0f;
constexpr float kBetweenRows = 200.0f;

QString text(const std::string &value) { return QString::fromStdString(value); }

PhSceneDirector *director() {
  return PhEditor::engine().findSubsystem<PhSceneDirector>();
}

QString nameOf(const PhSceneAssetInfo &asset) {
  return text(asset.label.substr(asset.label.find_last_of('/') + 1));
}

QString phaseText(PhSceneFlowPhase phase) {
  switch (phase) {
  case PhSceneFlowPhase::Settled:
    return {};
  case PhSceneFlowPhase::Reading:
    return QObject::tr("Reading");
  case PhSceneFlowPhase::Opening:
    return QObject::tr("Opening");
  case PhSceneFlowPhase::Loading:
    return QObject::tr("Loading");
  case PhSceneFlowPhase::Ready:
    return QObject::tr("Ready");
  case PhSceneFlowPhase::Starting:
    return QObject::tr("Starting");
  case PhSceneFlowPhase::Changing:
    return QObject::tr("Changing");
  }
  return {};
}

// Whether the component shows that camera: it may name the camera's node.
bool shows(const PhCameraSourceLayerComponent &source,
           const std::string &cameraId) {
  if (source.sourceCamera() == cameraId)
    return true;
  const auto camera = PhCameraFeed::findCamera(source.sourceCamera());
  return camera && camera->cameraId == cameraId;
}

void forEachLayer(PhLayer *layer, const std::function<void(PhLayer &)> &visit) {
  if (!layer)
    return;
  visit(*layer);
  for (PhLayer *child : layer->children())
    forEachLayer(child, visit);
}

// The layers of a scene that show a camera, and what speaks against making
// Scene Inputs of them.
struct Showing {
  std::vector<std::pair<PhLayer *, PhCameraSourceLayerComponent *>> layers;
  QString why;
};
Showing showing(PhScene &scene, const std::string &cameraId) {
  Showing all;
  auto *composite = dynamic_cast<PhSceneComposite *>(&scene);
  if (!composite)
    return all;
  // The clean plate of a camera is asked of the layer that shows it.
  std::vector<std::string> plates;
  forEachLayer(composite->rootLayer(), [&](PhLayer &layer) {
    if (const auto *plate = layer.getComponent<PhPlateSourceLayerComponent>())
      plates.push_back(plate->cameraLayer());
  });
  forEachLayer(composite->rootLayer(), [&](PhLayer &layer) {
    auto *source = layer.getComponent<PhCameraSourceLayerComponent>();
    if (!source || !shows(*source, cameraId))
      return;
    all.layers.emplace_back(&layer, source);
    const QString name = text(layer.name());
    if (layer.isLockedInHierarchy())
      all.why = QObject::tr("The layer \"%1\" is locked.").arg(name);
    else if (std::ranges::any_of(plates, [&](const std::string &plate) {
               return plate.empty() || plate == layer.id() ||
                      plate == source->id();
             }))
      all.why = QObject::tr("A Plate Source uses the layer \"%1\", and only "
                            "works with a Camera Source.")
                    .arg(name);
  });
  return all;
}

// A Scene Input in the place of each, which looks as it did. What there is to
// wire now.
std::vector<PhScenePin> giveInputs(PhCommandServer &commands,
                                   const Showing &shown) {
  std::vector<PhScenePin> pins;
  for (const auto &[layer, source] : shown.layers) {
    auto input = std::make_shared<PhSceneInputLayerComponent>();
    input->setFitMode(source->fitMode());
    input->setResolutionMode(source->resolutionMode());
    input->setShowBackground(source->showBackground());
    input->setEnabled(source->isEnabled());
    size_t index = 0;
    while (layer->nodeComponentAt(index) &&
           layer->nodeComponentAt(index) != static_cast<PhComponent *>(source))
      ++index;
    pins.push_back({.kind = PhScenePinKind::Input,
                    .objectId = input->id(),
                    .nodeId = layer->id(),
                    .name = layer->name()});
    commands.execute(std::make_unique<PhRemoveComponentCommand>(layer, index));
    commands.execute(std::make_unique<PhAddComponentCommand>(
        layer, std::move(input), index));
  }
  return pins;
}

} // namespace

PhSceneFlowView::PhSceneFlowView(QObject *parent) : QObject(parent) {}

void PhSceneFlowView::setView(const std::string &flowId,
                              PhCommandServer *commands,
                              const QVariantList &breadcrumb,
                              const QVariantList &nodes,
                              const QVariantList &connections) {
  const QVariantMap root =
      breadcrumb.isEmpty() ? QVariantMap() : breadcrumb.front().toMap();
  const QVariantMap shown =
      breadcrumb.isEmpty() ? QVariantMap() : breadcrumb.back().toMap();
  const bool wasAvailable = _available;
  _available = root.value("isSceneFlow").toBool();
  _flowId = flowId;
  _commands = commands;
  _setId = shown.value("insideFamily").toString().isEmpty()
               ? QString()
               : shown.value("id").toString();
  _setScenes = shown.value("scenes").toStringList();
  _nodes = nodes;
  _connections = connections;
  if (_available || wasAvailable) {
    _states = root.value("states").toList();
    refresh();
    emit changed();
  }
}

void PhSceneFlowView::poll() {
  if (!_available ||
      (_sinceLooked.isValid() && _sinceLooked.elapsed() < kLookEveryMs))
    return;
  const auto before =
      std::tuple(_now, _wires, _found, _outputs); // shared, not copied
  refresh();
  if (before != std::tuple(_now, _wires, _found, _outputs))
    emit changed();
}

void PhSceneFlowView::refresh() {
  _sinceLooked.start();
  _now.clear();
  _wires.clear();
  _found.clear();
  _links.clear();
  _outputs.clear();
  if (_commands && _commands->cursorPosition() != _refusedAt)
    _refused.clear();
  const PhSceneDirector *all = director();
  if (!_available || !all)
    return;

  if (const auto info = all->find(_flowId)) {
    _now = {{"playing", true},
            {"stateId", text(info->stateId)},
            {"state", text(info->state)},
            {"nextId", text(info->nextId)},
            {"next", text(info->next)},
            {"phase", phaseText(info->phase)},
            {"held", info->isHeld},
            {"seconds", static_cast<int>(std::floor(info->seconds))},
            {"problem", text(info->problem)}};
    QVariantMap tallies;
    for (const PhSceneFlowTally &each : all->tallies(_flowId))
      if (each.visits > 0) {
        const auto seconds = static_cast<qint64>(each.seconds);
        tallies[text(each.stateId)] =
            QStringLiteral("%1× %2:%3")
                .arg(each.visits)
                .arg(seconds / 60)
                .arg(seconds % 60, 2, 10, QLatin1Char('0'));
      }
    _now["tallies"] = tallies;
    _outputs = PhSceneFlowModel::outputRows();
  }
  if (_setId.isEmpty())
    return;

  // By the scene's asset: the node there is of it, and its pins' ports.
  const auto nodeOf = [&](const std::string &asset) {
    for (const QVariant &each : std::as_const(_nodes))
      if (each.toMap().value("sceneAsset").toString().toStdString() == asset)
        return each.toMap();
    return QVariantMap();
  };
  const auto dependencies = PhSceneBoard::dependencies();

  for (const QVariant &each : std::as_const(_nodes)) {
    const QVariantMap node = each.toMap();
    const auto asset =
        all->findSceneAsset(node.value("sceneAsset").toString().toStdString());
    if (!asset || asset->sceneId.empty())
      continue;
    for (const QVariant &one : node.value("inputPins").toList()) {
      const QVariantMap pin = one.toMap();
      const auto edge = std::ranges::find_if(
          dependencies, [&](const PhSceneDependency &edge) {
            return edge.kind == PhSceneDependencyKind::Wire &&
                   edge.downstreamSceneId == asset->sceneId &&
                   text(edge.viaId) == pin.value("objectId").toString();
          });
      if (edge == dependencies.end())
        continue;
      const bool isLatest = edge->policy == PhSceneSyncPolicy::Latest;
      for (const QVariant &wire : std::as_const(_connections))
        if (wire.toMap().value("to") == pin.value("port"))
          _wires[wire.toMap().value("id").toString()] = QVariantMap{
              {"latest", isLatest},
              {"text", isLatest
                           ? tr("Takes the latest picture: %1")
                                 .arg(text(edge->latestReason))
                           : tr("Waits for the picture of the same moment")}};
    }
  }

  // What the scenes show of each other without a wire saying so.
  for (const QString &id : std::as_const(_setScenes)) {
    const auto to = all->findSceneAsset(id.toStdString());
    if (!to || to->sceneId.empty())
      continue;
    for (const PhSceneDependency &edge : dependencies) {
      if (edge.downstreamSceneId != to->sceneId ||
          (edge.kind != PhSceneDependencyKind::CameraFeed &&
           edge.kind != PhSceneDependencyKind::RenderTexture))
        continue;
      const auto entry = all->findSceneAssetOfScene(edge.upstreamSceneId);
      if (!entry)
        continue;
      const QString key = text(edge.viaId + ">" + to->id);
      const bool isCamera = edge.kind == PhSceneDependencyKind::CameraFeed;
      const QString why =
          isCamera ? _refused.value(key)
                   : tr("It is shown through a Render Texture, which stays as "
                        "it is.");
      const QVariantMap fromNode = nodeOf(entry->id);
      QString port;
      for (const QVariant &pin : fromNode.value("outputPins").toList())
        if (pin.toMap().value("objectId").toString() == text(edge.viaId))
          port = pin.toMap().value("port").toString();
      const Link link{.key = key,
                      .fromAsset = entry->id,
                      .fromScene = edge.upstreamSceneId,
                      .toAsset = to->id,
                      .toScene = to->sceneId,
                      .cameraId = edge.viaId};
      _found.append(QVariantMap{
          {"key", key},
          {"fromPort", port},
          {"toNode", nodeOf(to->id).value("id").toString()},
          {"text", tr("%1 to %2")
                       .arg(isCamera ? text(edge.viaName) : nameOf(*entry),
                            nameOf(*to))},
          {"canTurn", why.isEmpty()},
          {"why", why}});
      if (isCamera)
        _links.push_back(link);
    }
  }
}

void PhSceneFlowView::goTo(const QString &stateId) {
  if (PhSceneDirector *all = director(); all && !stateId.isEmpty())
    all->goTo(stateId.toStdString(), _flowId);
}

void PhSceneFlowView::prepare(const QString &stateId) {
  if (PhSceneDirector *all = director(); all && !stateId.isEmpty())
    all->prepare(stateId.toStdString(), _flowId);
}

void PhSceneFlowView::take() {
  if (PhSceneDirector *all = director())
    all->take(_flowId);
}

void PhSceneFlowView::letGo() {
  if (PhSceneDirector *all = director())
    all->letGo(_flowId);
}

void PhSceneFlowView::resetStats() {
  PhEditor::engine().getSubsystem<PhOutputServer>().resetOutputStats();
  _sinceLooked.invalidate();
  poll();
}

void PhSceneFlowView::turnIntoWires(const QStringList &keys) {
  if (!_commands || _setId.isEmpty())
    return;
  std::vector<Link> links;
  for (const Link &link : _links)
    if (keys.isEmpty() || keys.contains(link.key))
      links.push_back(link);
  QStringList edited;
  {
    // ⚠️ Two scenes are edited, each on its own thread: always as a group.
    const PhCommandGroupScope step(_commands, 2, "Turn Into Wires");
    for (const Link &link : links)
      if (turnIntoWire(link))
        if (const auto asset = director()->findSceneAsset(link.toAsset))
          edited.append(text(asset->path));
  }
  edited.removeDuplicates();
  if (!_refused.isEmpty()) {
    _refusedAt = _commands->cursorPosition();
    refresh();
    emit changed();
  }
  for (const QString &path : std::as_const(edited))
    emit sceneEdited(path);
}

bool PhSceneFlowView::turnIntoWire(const Link &link) {
  auto &scenes = PhEditor::engine().getSubsystem<PhSceneServer>();
  const auto taker = scenes.findRuntimeForSceneId(link.toScene);
  const auto flow = scenes.findRuntimeForSceneId(_flowId);
  if (!taker || !flow)
    return false;

  std::vector<PhScenePin> inputs;
  QString why;
  taker->runTaskSync([&](PhScene &scene) {
    const Showing shown = showing(scene, link.cameraId);
    why = shown.why;
    if (why.isEmpty())
      inputs = giveInputs(*_commands, shown);
  });
  if (!why.isEmpty())
    _refused.insert(link.key, why);
  if (inputs.empty())
    return false;

  // ⚠️ The inputs are not on the board before their scene's next step.
  std::vector<PhScenePin> taken = phPinsOfScene(link.toScene);
  taken.insert(taken.end(), inputs.begin(), inputs.end());
  const std::vector<PhScenePin> given = phPinsOfScene(link.fromScene);
  const auto titleOf = [](const std::string &asset) {
    const auto info = director()->findSceneAsset(asset);
    return info ? nameOf(*info).toStdString() : std::string("Scene");
  };
  const std::string fromTitle = titleOf(link.fromAsset);
  const std::string toTitle = titleOf(link.toAsset);
  const std::string setId = _setId.toStdString();
  flow->runTaskSync([&](PhScene &scene) {
    auto *graphScene = dynamic_cast<PhGraphScene *>(&scene);
    PhGraph *graph = graphScene ? &graphScene->graph() : nullptr;
    PhGraphContainer *inside =
        graph ? graph->containerForGroup(setId) : nullptr;
    if (!inside)
      return;
    const auto nodeFor = [&](const std::string &asset, const std::string &title,
                             const std::vector<PhScenePin> &pins,
                             float column) {
      float bottom = -kBetweenRows;
      for (PhGraphNode *each : inside->nodes()) {
        auto *known = dynamic_cast<PhFlowSceneNode *>(each);
        if (known && known->sceneAsset() == asset) {
          known->follow(pins);
          return known;
        }
        bottom = std::max(bottom, each->position().y());
      }
      auto made = std::make_shared<PhFlowSceneNode>();
      made->setName(title);
      made->setSceneAsset(asset);
      made->setPosition({column, column > 0.0f ? std::max(bottom, 0.0f)
                                               : bottom + kBetweenRows});
      made->follow(pins);
      PhFlowSceneNode *node = made.get();
      _commands->execute(std::make_unique<PhAddGraphNodeCommand>(
          graph, std::move(made), setId));
      return node;
    };
    const auto portOf = [](PhFlowSceneNode &node, const std::string &objectId,
                           bool isInput) -> PhGraphPort * {
      for (PhGraphPort *port : node.allPorts())
        if (const auto *pin = node.pinOf(*port);
            pin && pin->objectId == objectId && port->isInput() == isInput)
          return port;
      return nullptr;
    };
    PhFlowSceneNode *from = nodeFor(link.fromAsset, fromTitle, given, 0.0f);
    PhFlowSceneNode *to =
        nodeFor(link.toAsset, toTitle, taken, kBetweenColumns);
    PhGraphPort *output = portOf(*from, link.cameraId, false);
    for (const PhScenePin &input : inputs)
      if (PhGraphPort *port = portOf(*to, input.objectId, true); port && output)
        _commands->execute(std::make_unique<PhConnectGraphCommand>(
            graph, output, port, setId));
  });
  return true;
}
