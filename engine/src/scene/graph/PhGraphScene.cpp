#include "scene/graph/PhGraphScene.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "core/PhRef.hpp"
#include "expression/PhExpressionRunner.hpp"
#include "graph/PhGraphArchive.hpp"
#include "graph/run/PhGraphRunServer.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/graph/PhGraphResource.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "serialization/PhReflectionArchive.hpp"

namespace {

// Has the scene's runtime do `work` with it, when it is open.
void postToScene(const PhRef<PhObject> &scene,
                 std::function<void(PhGraphScene &)> work) {
  if (auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>())
    if (auto runtime = scenes->findRuntimeForSceneId(scene.id()))
      runtime->postTask([work = std::move(work)](PhScene &it) {
        work(static_cast<PhGraphScene &>(it));
      });
}

} // namespace

struct PhGraphScene::Impl {
  PhGraph graph;
  // The graph asset it edits, when it is open on one rather than being a Graph
  // Scene: its model takes every edit, so what uses it follows unsaved.
  std::shared_ptr<PhGraphModelResource> edited;
  // Graphs it has as parts change while it stands still too.
  PhSignal<PhGraphsChangedEvent>::ConnectionId partsChanged = 0;

  void stopListening() {
    if (auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>())
      runs->graphsChanged().disconnect(partsChanged);
    partsChanged = 0;
  }
};

PhGraphScene::PhGraphScene()
    : PhScene(SceneType::SceneGraph), _impl(std::make_unique<Impl>()) {
  // Its nodes are touched on the scene's thread.
  _impl->graph.setAffinity(static_cast<const PhScene *>(this));
  // Found by id when it is called: the scene may be gone by then.
  _impl->graph.setWake([self = PhRef<PhObject>(this)] {
    postToScene(self, [](PhGraphScene &) {});
  });
}

PhGraphScene::~PhGraphScene() {
  if (sceneState() != SceneState::Stopped)
    stop();
  if (isLoaded())
    unload();
  _impl->stopListening();
}

PhGraph &PhGraphScene::graph() { return _impl->graph; }
const PhGraph &PhGraphScene::graph() const { return _impl->graph; }

PhGraphExecution PhGraphScene::execution() const {
  return _impl->graph.execution();
}

void PhGraphScene::setExecution(PhGraphExecution execution) {
  if (_impl->graph.execution() == execution)
    return;
  _impl->graph.setExecution(execution);
  notifyPropertyChanged("execution");
}

bool PhGraphScene::editsGraph() const { return _impl->edited != nullptr; }

bool PhGraphScene::editResource(std::shared_ptr<PhResource> resource) {
  auto graph = std::dynamic_pointer_cast<PhGraphModelResource>(resource);
  if (!graph)
    return false;
  _impl->edited = std::move(graph);
  _impl->graph.setFamily(_impl->edited->graphFamily());
  // Never played: a Graph's Graph Input's button runs the Graph, as a trial
  // whose values its canvas shows.
  if (std::dynamic_pointer_cast<PhGraphResource>(_impl->edited))
    _impl->graph.setTrial([id = _impl->edited->id()](const PhVariant &input) {
      if (auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>())
        runs->start(id, input);
    });
  const PhArchive model = _impl->edited->model();
  // A new Graph has none yet: an empty graph.
  return model.isNull() || PhGraphArchive::loadGraph(_impl->graph, model);
}

std::shared_ptr<PhResource> PhGraphScene::editedResource() const {
  return _impl->edited;
}

void PhGraphScene::formChanged(const PhArchive &form) {
  if (_impl->edited)
    _impl->edited->setModel(form);
}

PhTypeInfo *PhGraphScene::ownType() const {
  return PhTypeRegistry::getType<PhGraphScene>();
}

PhArchive PhGraphScene::saveArchive() const {
  // The graph's nodes and wires, with the scene's own values beside them.
  PhArchive root = PhGraphArchive::saveGraph(_impl->graph);
  if (_impl->edited)
    return root;
  PhArchive own =
      PhReflectionArchive::save(const_cast<PhGraphScene *>(this), ownType());
  // A scene is named by its asset's file (PhSceneServer); a copy here would
  // only go stale when the file is renamed. The id in the file is the graph's:
  // what its runs are known by, the same open or read from the file.
  own.remove("name");
  own.remove("id");
  for (const auto &[key, value] : own.members())
    if (!root.find(key))
      root[key] = value;
  return root;
}

bool PhGraphScene::loadArchive(const PhArchive &archive) {
  if (!archive.isObject())
    return false;
  PhArchive own = archive;
  // The graph's (saveArchive); two objects with one id would resolve to
  // whichever took it last.
  own.remove("id");
  PhReflectionArchive::load(this, ownType(), own);
  return PhGraphArchive::loadGraph(_impl->graph, archive);
}

bool PhGraphScene::saveToFile(const std::string &path) const {
  if (_impl->edited) {
    // The Graph writes its own file.
    _impl->edited->setModel(saveArchive());
    return _impl->edited->saveSource(path);
  }
  return PhArchiveFile::write(path, saveArchive(),
                              PhGraphArchive::formatFor(path));
}

bool PhGraphScene::loadFromFile(const std::string &path) {
  const std::optional<PhArchive> archive =
      PhArchiveFile::read(path, PhGraphArchive::formatFor(path));
  return archive && loadArchive(*archive);
}

std::vector<PhObject *> PhGraphScene::collectObjects() const {
  return _impl->graph.collectObjects();
}

void PhGraphScene::previewExpressions() { _impl->graph.previewExpressions(); }

bool PhGraphScene::settleLinks(bool ifOthersChanged) {
  return _impl->graph.settleLinks(ifOthersChanged);
}

std::vector<PhLinkEdit> PhGraphScene::takeLinkEdits() {
  return _impl->graph.takeLinkEdits();
}

PhObject *PhGraphScene::standInFor(const PhTypeInfo &type) {
  return _impl->graph.typeInfo()->isDerivedFrom(&type) ? &_impl->graph
                                                       : nullptr;
}

void PhGraphScene::onSceneLoad() {
  _impl->graph.setName(name());
  _impl->graph.loadNode();
  if (auto *runs = PhEngine::instance().findSubsystem<PhGraphRunServer>();
      runs && !_impl->partsChanged)
    _impl->partsChanged = runs->graphsChanged().connect(
        [self = PhRef<PhObject>(this)](const PhGraphsChangedEvent &) {
          postToScene(
              self, [](PhGraphScene &scene) { scene.graph().refreshParts(); });
        });
}

void PhGraphScene::onSceneUnload() {
  _impl->stopListening();
  _impl->graph.unloadNode();
  // Closed without saving: what plays the Graph goes back to its file.
  if (_impl->edited && _impl->edited->isDirty())
    _impl->edited->reload();
}

void PhGraphScene::onSceneStart() {
  _impl->graph.setName(name());
  _impl->graph.startNode();
}

void PhGraphScene::onSceneStop() { _impl->graph.stopNode(); }

void PhGraphScene::onSceneUpdate(double deltaTime) {
  _impl->graph.updateNode(deltaTime);
}

PH_REGISTRATION {
  PhType<PhGraphScene>("GraphScene")
      .module("SceneGraph")
      .constructor<>()
      .base<PhScene>()
      .typeMeta(PhMeta::Description,
                "Graphs and nodes put together into what runs while the "
                "project plays: every frame, or once for each event.")
      .typeMeta(PhMeta::SceneKind, "Graph")
      .typeMeta(PhMeta::AssetIcon, "binary-tree")
      .typeMeta(PhMeta::AssetColor, "#c586c0")
      .property("execution", &PhGraphScene::execution,
                &PhGraphScene::setExecution)
      .meta(PhMeta::Description,
            "Continuous steps the graph every frame, with the latest values: "
            "sensors, pictures, sound, robots. OneShot has each event (a "
            "webhook, a mail, a schedule, a press of a trigger) run a copy of "
            "the graph of its own to its end, many at once.")
      .readOnlyProperty("editsGraph", &PhGraphScene::editsGraph)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether it is a graph asset opened to be edited: its file is "
            "the asset's, and holds the graph alone.")
      .readOnlyProperty("graph",
                        [](const PhGraphScene &s) {
                          return const_cast<PhGraph *>(&s.graph());
                        })
      .meta(PhMeta::Description, "What it plays: its nodes and wires.");
}
