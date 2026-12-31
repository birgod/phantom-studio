#include "scene/PhScene.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhStepProfile.hpp"
#include "expression/PhExpressionRunner.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhSnapshotsResource.hpp"
#include "resource/control/PhTableResource.hpp"
#include "resource/control/PhVariablesResource.hpp"
#include "scene/PhAnimationPreview.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/PhSceneSettings.hpp"
#include "scene/PhTreeChanges.hpp"
#include "scene/PhTreePasses.hpp"
#include "settings/PhSettingsServer.hpp"

#include <set>

namespace {
// Whether it was made for a use of a prefab, and is saved nowhere: one that is
// being edited is as it was set by hand.
bool isMadeByPrefab(PhObject &object) {
  const auto *node = dynamic_cast<const PhSceneNode *>(&object);
  if (const auto *component = dynamic_cast<const PhComponent *>(&object))
    node = component->ownerNode();
  return node && node->hasFlag(PhNodeFlag::OfPrefab) &&
         node->hasFlag(PhNodeFlag::NotSerializable);
}
} // namespace

struct PhScene::Impl {
  SceneType sceneType;
  SceneState sceneState = SceneState::Stopped;
  bool loaded = false;
  bool autoStart = true;
  bool waitForSources = true;
  bool followDisplay = true;
  PhFrameRate frameRate = PhFrameRate::Fps_60;
  float customFrameRate = 60.0f;
  PhSceneColorMode colorMode = PhSceneColorMode::Sdr;
  uint32_t renderWidth = 1920;
  uint32_t renderHeight = 1080;
  double contentTime = 0.0;
  std::set<const void *> wholeSteps; // who asks for them
  PhTreeChanges treeChanges;
  PhTreeChanges stateChanges;
  PhTreePasses treePasses;
  PhExpressionRunner expressions;
  // Of what is made by prefabs, while nothing plays.
  PhExpressionRunner shownExpressions;
  PhAnimationPreview animationPreview;
};

PhScene::PhScene(SceneType type) : _impl(std::make_unique<Impl>()) {
  _impl->sceneType = type;
  // A scene is its own: a call on it ("create a node") runs on its thread.
  setAffinity(static_cast<const PhScene *>(this));
  // New scenes start at the project's rate and colour; loading one overwrites
  // these from its own serialized values.
  if (const auto *settings = PhSettingsServer::section<PhSceneSettings>()) {
    _impl->frameRate = settings->defaultFrameRate;
    _impl->colorMode = settings->defaultColorMode;
  }
}

PhScene::~PhScene() {
  if (_impl->sceneState != SceneState::Stopped) {
    stop();
  }
}

void PhScene::load() {
  if (_impl->loaded)
    return;
  _impl->loaded = true;
  onSceneLoad();
}

void PhScene::unload() {
  if (!_impl->loaded)
    return;
  if (_impl->sceneState != SceneState::Stopped)
    stop();
  onSceneUnload();
  _impl->loaded = false;
}

PhAnimationPreview &PhScene::animationPreview() const {
  return _impl->animationPreview;
}

uint64_t PhScene::treeRevision() const { return _impl->treeChanges.now(); }

PhTreeChanges &PhScene::treeChanges() const { return _impl->treeChanges; }

uint64_t PhScene::stateRevision() const { return _impl->stateChanges.now(); }

PhTreeChanges &PhScene::stateChanges() const { return _impl->stateChanges; }

const PhTreePasses &PhScene::treePasses() const { return _impl->treePasses; }

bool PhScene::isLoaded() const { return _impl->loaded; }

void PhScene::start() {
  if (_impl->sceneState != SceneState::Stopped || !plays()) {
    return;
  }
  _impl->animationPreview.end();
  // start() requires a loaded scene: onLoad resolves serialized references
  // (e.g. sprite textures from their asset path).
  if (!_impl->loaded) {
    load();
  }
  _impl->sceneState = SceneState::Running;
  PhVariablesResource::sceneStarted();
  PhTableResource::sceneStarted();
  PhSnapshotsResource::sceneStarted();
  _impl->shownExpressions.stop();
  _impl->expressions.start([this] { return expressionObjects(); });
  onSceneStart();
}

void PhScene::stop() {
  if (_impl->sceneState == SceneState::Stopped) {
    return;
  }
  onSceneStop();
  // After whatever sets properties as it stops: that stays.
  _impl->expressions.stop();
  _impl->sceneState = SceneState::Stopped;
  PhVariablesResource::sceneStopped();
  PhTableResource::sceneStopped();
  PhSnapshotsResource::sceneStopped();
}

void PhScene::update(double deltaTime) {
  if (_impl->sceneState != SceneState::Running) {
    return;
  }
  step(deltaTime);
}

void PhScene::step(double deltaTime) {
  PhStepProfile::Part part(PhStepPart::Update);
  onSceneUpdate(deltaTime);
  // After the graphs, so that one just recalled is on its way this frame.
  if (_impl->sceneState != SceneState::Stopped)
    PhSnapshotsResource::step([this] { return collectObjects(); });
  // Last: what a graph, a script or a timeline put in the same property gives
  // way, and what they put in others is read as it now is.
  if (_impl->sceneState != SceneState::Stopped)
    _impl->expressions.step([this] { return expressionObjects(); }, deltaTime);
}

void PhScene::previewExpressions() {
  // Those of a prefab are there to be seen (showExpressions).
  _impl->expressions.preview([this] {
    std::vector<PhObject *> objects = expressionObjects();
    std::erase_if(objects, [](PhObject *object) {
      return object && isMadeByPrefab(*object);
    });
    return objects;
  });
}

bool PhScene::showExpressions() {
  if (_impl->sceneState != SceneState::Stopped)
    return false;
  return _impl->shownExpressions.show([this] {
    std::vector<PhObject *> objects = expressionObjects();
    std::erase_if(objects, [](PhObject *object) {
      return !object || PhObjectExpressions::of(*object).empty() ||
             !isMadeByPrefab(*object);
    });
    return objects;
  });
}

bool PhScene::settleLinks(bool ifOthersChanged) {
  return _impl->expressions.settle([this] { return expressionObjects(); },
                                   ifOthersChanged);
}

std::vector<PhLinkEdit> PhScene::takeLinkEdits() {
  return _impl->expressions.takeEdits();
}

std::vector<PhObject *> PhScene::expressionObjects() const {
  return collectObjects();
}

bool PhScene::advanceContent(double seconds) {
  _impl->contentTime = seconds;
  updateContent();
  // What goes by the size of a text, and a text that is moved by a number.
  if (!showExpressions())
    return false;
  updateContent();
  return true;
}

void PhScene::setTakesWholeSteps(const void *who, bool whole) {
  if (whole)
    _impl->wholeSteps.insert(who);
  else
    _impl->wholeSteps.erase(who);
}

bool PhScene::takesWholeSteps() const { return !_impl->wholeSteps.empty(); }

double PhScene::contentTime() const { return _impl->contentTime; }

void PhScene::pause() {
  if (_impl->sceneState != SceneState::Running) {
    return;
  }
  _impl->sceneState = SceneState::Paused;
  onScenePause();
}

void PhScene::resume() {
  if (_impl->sceneState != SceneState::Paused) {
    return;
  }
  _impl->sceneState = SceneState::Running;
  onSceneResume();
}

PhScene::SceneType PhScene::sceneType() const { return _impl->sceneType; }

PhScene::SceneState PhScene::sceneState() const { return _impl->sceneState; }

void PhScene::setRenderTargetSize(uint32_t width, uint32_t height) {
  _impl->renderWidth = width;
  _impl->renderHeight = height;
}

uint32_t PhScene::renderTargetWidth() const { return _impl->renderWidth; }
uint32_t PhScene::renderTargetHeight() const { return _impl->renderHeight; }

void PhScene::onSceneEvent(const PhEvent &) {}
void PhScene::onSceneEvent(const PhEventEnvelope &event) {
  onSceneEvent(event.event);
}

bool PhScene::isRunning() const {
  return _impl->sceneState == SceneState::Running;
}

void PhScene::setRunning(bool running) {
  if (running)
    start();
  else
    stop();
}

bool PhScene::autoStart() const { return _impl->autoStart; }

void PhScene::setAutoStart(bool autoStart) { _impl->autoStart = autoStart; }

bool PhScene::waitForSources() const { return _impl->waitForSources; }

void PhScene::setWaitForSources(bool wait) {
  if (_impl->waitForSources == wait)
    return;
  _impl->waitForSources = wait;
  notifyPropertyChanged("waitForSources");
}

bool PhScene::followDisplay() const { return _impl->followDisplay; }

void PhScene::setFollowDisplay(bool follow) {
  if (_impl->followDisplay == follow)
    return;
  _impl->followDisplay = follow;
  notifyPropertyChanged("followDisplay");
}

PhFrameRate PhScene::frameRate() const { return _impl->frameRate; }

void PhScene::setFrameRate(PhFrameRate frameRate) {
  _impl->frameRate = frameRate;
}

float PhScene::customFrameRate() const { return _impl->customFrameRate; }

void PhScene::setCustomFrameRate(float fps) { _impl->customFrameRate = fps; }

float PhScene::resolvedFps() const {
  return phFrameRateToFps(_impl->frameRate, _impl->customFrameRate);
}

PhFrameRatio PhScene::resolvedFrameRatio() const {
  return phFrameRateToRatio(_impl->frameRate, _impl->customFrameRate);
}

PhSceneColorMode PhScene::colorMode() const { return _impl->colorMode; }

void PhScene::setColorMode(PhSceneColorMode mode) {
  if (_impl->colorMode == mode)
    return;
  _impl->colorMode = mode;
  notifyPropertyChanged("colorMode");
}

void PhScene::onSceneLoad() {}
void PhScene::onSceneUnload() {}
void PhScene::onSceneStart() {}
void PhScene::onSceneStop() {}
void PhScene::onScenePause() {}
void PhScene::onSceneResume() {}
void PhScene::onSceneUpdate(double) {}

bool PhScene::dispatchEvent(const PhEvent &event) {
  onSceneEvent(event);
  return false;
}

bool PhScene::dispatchEvent(const PhEventEnvelope &event) {
  return dispatchEvent(event.event);
}

void PhScene::flushPendingDeletions() {}

std::vector<PhObject *> PhScene::collectObjects() const { return {}; }

std::vector<PhCameraFeedSource>
PhScene::feedCameras(const PhSceneObjectDirectory &) const {
  return {};
}

PhObject *PhScene::findObjectById(std::string_view id) const {
  if (id.empty())
    return nullptr;
  // One of its tree is known by its id, without going through thousands. ⚠️
  // Another scene's is not to be touched here, on this one's thread.
  if (const PhSceneNode *root = rootSceneNode()) {
    const PhRef<PhObject> known = PhObjectRegistry::find(std::string(id));
    if (known.affinity() == static_cast<const PhScene *>(this)) {
      PhObject *object = known.get();
      const auto *component = dynamic_cast<const PhComponent *>(object);
      const auto *node = component ? component->ownerNode()
                                   : dynamic_cast<const PhSceneNode *>(object);
      if (node && node != root && node->scene() == this)
        return object;
    }
  }
  for (auto *object : collectObjects())
    if (object && object->id() == id)
      return object;
  return nullptr;
}

PhObject *PhScene::findObjectByIdString(const std::string &id) const {
  return findObjectById(id);
}

void PhScene::setSceneState(SceneState state) { _impl->sceneState = state; }

bool PhScene::saveToFile(const std::string &) const { return false; }

PhArchive PhScene::saveArchive() const { return {}; }

bool PhScene::loadFromFile(const std::string &) { return false; }

PH_REGISTRATION {
  PhEnum<PhSceneColorMode>("SceneColorMode")
      .module("Scene")
      .value("SDR", PhSceneColorMode::Sdr)
      .value("HDR", PhSceneColorMode::Hdr)
      .value("SDR8", PhSceneColorMode::Sdr8);

  // "running" is transient live state, intentionally not reflected: it must not
  // be serialized nor applied mid-load. Persistence of the running state is
  // carried by "autoStart" (set to isRunning() on save, honored on open).
  PhType<PhScene>("Scene")
      .module("Scene")
      .base<PhObject>()
      .typeMeta(PhMeta::AssetKind, "scene")
      .typeMeta(PhMeta::AssetColor, "#dcdcaa")
      // Every kind of scene -- a plugin's included -- under one "New Asset"
      // group, inherited down the type chain like the kind and colour above.
      .typeMeta(PhMeta::Category, "Scene")
      .beginEnum<PhScene::SceneType>("SceneType")
      .value("Scene3D", PhScene::SceneType::Scene3D)
      .value("Scene2D", PhScene::SceneType::Scene2D)
      .value("SceneComposite", PhScene::SceneType::SceneComposite)
      .value("SceneGraph", PhScene::SceneType::SceneGraph)
      .value("Custom", PhScene::SceneType::Custom)
      .endEnum()
      .beginEnum<PhScene::SceneState>("SceneState")
      .value("Stopped", PhScene::SceneState::Stopped)
      .value("Running", PhScene::SceneState::Running)
      .value("Paused", PhScene::SceneState::Paused)
      .endEnum()
      .readOnlyProperty("loaded", &PhScene::isLoaded)
      .readOnlyProperty("sceneType", &PhScene::sceneType)
      .readOnlyProperty("sceneState", &PhScene::sceneState)
      .readOnlyProperty("renderTargetWidth",
                        [](const PhScene &s) {
                          return static_cast<int64_t>(s.renderTargetWidth());
                        })
      .readOnlyProperty("renderTargetHeight",
                        [](const PhScene &s) {
                          return static_cast<int64_t>(s.renderTargetHeight());
                        })
      .readOnlyProperty("resolvedFps", &PhScene::resolvedFps)
      .property("autoStart", &PhScene::autoStart, &PhScene::setAutoStart)
      .meta(PhMeta::EditorVisible, false)
      .property("frameRate", &PhScene::frameRate, &PhScene::setFrameRate)
      .property("customFrameRate", &PhScene::customFrameRate,
                &PhScene::setCustomFrameRate)
      .property("colorMode", &PhScene::colorMode, &PhScene::setColorMode)
      .meta(PhMeta::Description,
            "What the scene draws its pictures in. SDR draws them as a "
            "usual screen shows them. HDR draws in linear light, so an HDR "
            "source keeps its "
            "highlights and layers blend as light does; each output turns "
            "it into what its signal carries. SDR8 draws SDR in 8 bits: "
            "less memory and a little faster, but gradients that fade out "
            "can show steps.")
      .property("waitForSources", &PhScene::waitForSources,
                &PhScene::setWaitForSources)
      .property("followDisplay", &PhScene::followDisplay,
                &PhScene::setFollowDisplay)
      .method("saveToFile", &PhScene::saveToFile)
      .params({"path"})
      .method("loadFromFile", &PhScene::loadFromFile)
      .params({"path"})
      .method("load", &PhScene::load)
      .method("unload", &PhScene::unload)
      .method("isLoaded", &PhScene::isLoaded)
      .method("start", &PhScene::start)
      .method("stop", &PhScene::stop)
      .method("update", &PhScene::update)
      .params({"deltaTime"})
      .method("step", &PhScene::step)
      .params({"deltaTime"})
      .defaults({1.0 / 60.0})
      .method("pause", &PhScene::pause)
      .method("resume", &PhScene::resume)
      .method("isRunning", &PhScene::isRunning)
      .method("setRenderTargetSize", &PhScene::setRenderTargetSize)
      .params({"width", "height"})
      .method("collectObjects", &PhScene::collectObjects)
      .method("findObjectById", &PhScene::findObjectByIdString)
      .params({"id"})
      .method("flushPendingDeletions", &PhScene::flushPendingDeletions);
}
