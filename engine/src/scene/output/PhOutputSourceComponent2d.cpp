#include "PhOutputSourceComponent2d.hpp"
#include "PhCanvasTextureResource.hpp"
#include "PhComponentRules.hpp"
#include "PhEngine.hpp"
#include "PhReflection.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include <atomic>

namespace {
// Source viewport ids live in a tagged high range so they never collide with
// the editor's viewports or the output server's, all of which can register
// requests on the same runtime.
constexpr uint64_t kSourceViewportTag = 0x50C0ull << 48;

uint64_t nextViewportId() {
  static std::atomic<uint64_t> counter{1};
  return kSourceViewportTag | counter.fetch_add(1);
}
} // namespace

struct PhOutputSourceComponent2d::Impl {
  std::string sourceScene;
  std::string sourceCanvas;
  PhSharedRef<PhTextureResource> sourceTexture;

  // Frames from the named canvas land here. Not an asset: it exists only to
  // give the renderer something of the type it expects.
  std::shared_ptr<PhCanvasTextureResource> canvasTexture;

  uint64_t viewportId = 0;
  // Runtime the request is registered on. Weak: the source scene can close
  // while this stays, and reopening gives a different runtime.
  std::weak_ptr<PhSceneRuntime> runtime;
  uint64_t lastFrameIndex = 0;

  void detach() {
    if (auto locked = runtime.lock(); locked && viewportId != 0)
      locked->removeRenderRequest(viewportId);
    runtime.reset();
    lastFrameIndex = 0;
    if (canvasTexture)
      canvasTexture->publish(nullptr);
  }
};

PhOutputSourceComponent2d::PhOutputSourceComponent2d()
    : _impl(std::make_unique<Impl>()) {
  _impl->viewportId = nextViewportId();
}

PhOutputSourceComponent2d::~PhOutputSourceComponent2d() { _impl->detach(); }

void PhOutputSourceComponent2d::setSourceScene(const std::string &assetPath) {
  if (_impl->sourceScene == assetPath)
    return;
  _impl->sourceScene = assetPath;
  _impl->detach();
  notifyPropertyChanged("sourceScene");
}

const std::string &PhOutputSourceComponent2d::getSourceScene() const {
  return _impl->sourceScene;
}

void PhOutputSourceComponent2d::setSourceCanvas(const std::string &nodeId) {
  if (_impl->sourceCanvas == nodeId)
    return;
  _impl->sourceCanvas = nodeId;
  _impl->detach();
  notifyPropertyChanged("sourceCanvas");
}

const std::string &PhOutputSourceComponent2d::getSourceCanvas() const {
  return _impl->sourceCanvas;
}

void PhOutputSourceComponent2d::setSourceTexture(
    PhSharedRef<PhTextureResource> texture) {
  if (_impl->sourceTexture.get() == texture.get())
    return;
  if (_impl->sourceTexture)
    _impl->sourceTexture->disable();
  _impl->sourceTexture = std::move(texture);
  // The claim is what makes a media texture decode and a render target exist:
  // a screen showing one is a user of it like any other.
  if (_impl->sourceTexture)
    _impl->sourceTexture->enable();
  notifyPropertyChanged("sourceTexture");
}

PhSharedRef<PhTextureResource>
PhOutputSourceComponent2d::getSourceTexture() const {
  return _impl->sourceTexture;
}

std::string PhOutputSourceComponent2d::describeSource() const {
  if (!_impl->sourceCanvas.empty())
    return _impl->sourceScene + " / " + _impl->sourceCanvas;
  if (_impl->sourceTexture)
    return _impl->sourceTexture->getName();
  return {};
}

PhTextureResource *PhOutputSourceComponent2d::texture() const {
  if (!_impl->sourceCanvas.empty())
    return _impl->canvasTexture.get();
  return _impl->sourceTexture.get();
}

void PhOutputSourceComponent2d::onUpdateContent() {
  if (_impl->sourceTexture)
    _impl->sourceTexture->update();

  if (_impl->sourceScene.empty() || _impl->sourceCanvas.empty()) {
    _impl->detach();
    return;
  }

  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!scenes)
    return;

  // Resolved every step rather than held: the source scene can be closed and
  // reopened, and the answer is a different runtime each time. A closed scene
  // is not an error -- there is simply nothing to show yet.
  const std::string sceneId = scenes->getSceneId(_impl->sourceScene);
  auto runtime =
      sceneId.empty() ? nullptr : scenes->getRuntimeForSceneId(sceneId);
  if (!runtime) {
    if (!_impl->runtime.expired())
      _impl->detach();
    return;
  }

  if (_impl->runtime.lock() != runtime) {
    _impl->detach();
    // Asking is what makes that scene draw the canvas: the request is the whole
    // of the routing, and it goes away with this component.
    PhSceneRenderRequest request;
    request.viewportId = _impl->viewportId;
    request.width = 1;
    request.height = 1;
    request.editorView = false;
    request.enabled = true;
    request.canvasId = _impl->sourceCanvas;
    runtime->setRenderRequest(std::move(request));
    _impl->runtime = runtime;
  }

  auto frame = runtime->latestGpuFrame(_impl->viewportId);
  if (!frame || !frame->isValid() || frame->frameIndex == _impl->lastFrameIndex)
    return;
  _impl->lastFrameIndex = frame->frameIndex;
  if (!_impl->canvasTexture) {
    _impl->canvasTexture = std::make_shared<PhCanvasTextureResource>();
    _impl->canvasTexture->enable();
  }
  _impl->canvasTexture->publish(frame->texture);
}

void PhOutputSourceComponent2d::onUnload() {
  _impl->detach();
  if (_impl->sourceTexture)
    _impl->sourceTexture->disable();
}

PH_REGISTRATION {
  PhType<PhOutputSourceComponent2d>("OutputSourceComponent2d")
      .module("SceneOutput")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Source")
      .type_meta(PhMeta::PresetCategory, "Output")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(PhMeta::SceneKind, "Output")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhTextureProvider2d::Role))
      .property("sourceScene", &PhOutputSourceComponent2d::getSourceScene,
                &PhOutputSourceComponent2d::setSourceScene)
      .property("sourceCanvas", &PhOutputSourceComponent2d::getSourceCanvas,
                &PhOutputSourceComponent2d::setSourceCanvas)
      .property("sourceTexture", &PhOutputSourceComponent2d::getSourceTexture,
                &PhOutputSourceComponent2d::setSourceTexture)
      .readonly_property("sourceDescription",
                         &PhOutputSourceComponent2d::describeSource);
}
