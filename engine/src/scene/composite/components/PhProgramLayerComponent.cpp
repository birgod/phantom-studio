#include "scene/composite/components/PhProgramLayerComponent.hpp"

#include "PhEngine.hpp"
#include "core/PhLease.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhShowClock.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhColorConvertBlit.hpp"
#include "render/PhOutputCompositor.hpp"
#include "render/PhTransitionRenderer.hpp"
#include "resource/texture/PhCanvasTextureResource.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhCanvasFeed.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneDirector.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerRenderTarget.hpp"
#include "scene/composite/PhSceneComposite.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace {

constexpr int kMaxSide = 8192;
constexpr PhColor kNothing{0.0f, 0.0f, 0.0f, 0.0f};

int sideOf(float pixels) {
  return std::clamp(static_cast<int>(std::lround(pixels)), 1, kMaxSide);
}

// A picture of another scene, and what brings it here.
struct Source {
  PhScenePicture picture;
  std::shared_ptr<PhCanvasFeed> canvas;
  std::shared_ptr<PhCameraFeed> camera;
  // The camera's in the size the layer has now, until it has a picture.
  std::shared_ptr<PhCameraFeed> resized;

  bool hasFrame() const {
    return canvas ? canvas->hasFrame() : camera && camera->hasFrame();
  }
  PhTextureResource *texture() const {
    if (!hasFrame())
      return nullptr;
    return canvas ? static_cast<PhTextureResource *>(&canvas->texture())
                  : &camera->texture();
  }
  void seek(int width, int height) {
    if (!picture.canvasId.empty()) {
      if (!canvas)
        canvas = PhCanvasFeed::acquire(picture.sceneId, picture.canvasId);
      return;
    }
    const auto fits = [&](const std::shared_ptr<PhCameraFeed> &feed) {
      return feed && feed->width() == width && feed->height() == height;
    };
    if (fits(camera)) {
      resized.reset();
      return;
    }
    if (!fits(resized))
      resized = PhCameraFeed::acquire(picture.sceneId, picture.cameraId, width,
                                      height, {.background = true});
    if (!camera || (resized && resized->hasFrame()))
      camera = std::exchange(resized, nullptr);
  }
};

std::shared_ptr<PhGpuTexture> newTarget(PhGpuDevice &device, int width,
                                        int height, PhGpuTextureFormat format) {
  std::shared_ptr<PhGpuTexture> texture = device.newTexture();
  texture->setType(PhGpuTextureType::Texture2D);
  texture->setFormat(format);
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  texture->setSize(static_cast<uint32_t>(width), static_cast<uint32_t>(height));
  texture->setMipLevels(1);
  texture->setSampleCount(PhGpuSampleCount::Count1);
  texture->setClearColor(kNothing);
  return texture->create() ? texture : nullptr;
}

} // namespace

struct PhProgramLayerComponent::Impl {
  std::string sourceFlow;
  std::unique_ptr<PhProgramViewer> viewer;

  PhProgram program;
  std::vector<Source> sources; // of its pictures that there are
  // What is shown. It stays until the next has a picture to show.
  Source shown;
  PhVector2f shownSize{0.0f, 0.0f};
  bool isChanging = false;
  // The last step put another picture in its place, or none.
  bool isAnother = false;

  // The two as they lie on the layer, and the mix of them.
  std::shared_ptr<PhGpuTexture> from, to, mix;
  PhLease<PhCanvasTextureResource> mixed;
  bool isMixed = false; // `mixed` holds a picture of this change
  uint64_t mixedEpoch = 0;
  PhLease<PhTextureResource> pattern;
  std::unique_ptr<PhGpuSampler> sampler;
  PhOutputCompositor compositor;
  PhTransitionRenderer transition{PhGpuSampleCount::Count1};

  const Source *find(const PhScenePicture &picture) const {
    const auto it = std::ranges::find_if(sources, [&](const Source &each) {
      return each.picture.isSame(picture);
    });
    return it != sources.end() ? &*it : nullptr;
  }
  void seek(const PhLayer &node);
  bool ensureTargets(int width, int height, PhGpuTextureFormat format);
  void releaseMix();
  void lay(PhGpuCommandBuffer &cb, const Source *source, PhGpuTexture &target);
};

// Asks for the pictures the program has, and lets go of the others.
void PhProgramLayerComponent::Impl::seek(const PhLayer &node) {
  const std::string own = node.scene() ? node.scene()->id() : std::string();
  std::vector<Source> wanted;
  for (const PhScenePicture *picture :
       {&program.on, &program.before, &program.next}) {
    if (picture->isEmpty() || picture->sceneId == own ||
        std::ranges::any_of(wanted, [&](const Source &each) {
          return each.picture.isSame(*picture);
        }))
      continue;
    const Source *had = find(*picture);
    Source &source =
        wanted.emplace_back(had ? *had : Source{.picture = *picture});
    source.seek(sideOf(node.size().x()), sideOf(node.size().y()));
  }
  sources = std::move(wanted);
}

bool PhProgramLayerComponent::Impl::ensureTargets(int width, int height,
                                                  PhGpuTextureFormat format) {
  auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
  auto *device = gpu ? gpu->device() : nullptr;
  if (!device)
    return false;
  for (auto *target : {&from, &to, &mix})
    if (const auto &had = *target;
        !had || had->format() != format ||
        had->width() != static_cast<uint32_t>(width) ||
        had->height() != static_cast<uint32_t>(height)) {
      *target = newTarget(*device, width, height, format);
      if (!*target)
        return false;
    }
  if (!sampler)
    sampler = PhColorConvertBlit::newSampler();
  return sampler != nullptr;
}

// ⚠️ Under the GPU lock, as all that lets go of what may be drawn with.
void PhProgramLayerComponent::Impl::releaseMix() {
  isMixed = false;
  if (mixed)
    mixed->publish(nullptr);
  from.reset();
  to.reset();
  mix.reset();
  pattern.reset();
}

// All of a picture, as large as there is room for it, in the colours and the
// coverage of a canvas of this scene: two that are mixed have to hold the same.
void PhProgramLayerComponent::Impl::lay(PhGpuCommandBuffer &cb,
                                        const Source *source,
                                        PhGpuTexture &target) {
  std::vector<PhOutputFeed> feeds;
  PhTextureResource *texture = source ? source->texture() : nullptr;
  if (PhGpuTexture *gpu = texture ? texture->gpuTexture() : nullptr;
      gpu && gpu->isValid()) {
    PhOutputFeed feed;
    feed.texture = gpu;
    feed.premultiplied = texture->isPremultiplied();
    feeds.push_back(feed);
  }
  PhColorSpace space;
  if (phHoldsLinearLight(target.format()))
    space.transfer = PhColorTransfer::Linear;
  compositor.render(cb, target, feeds, kNothing, space);
}

PhProgramLayerComponent::PhProgramLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhProgramLayerComponent::~PhProgramLayerComponent() = default;

void PhProgramLayerComponent::setSourceFlow(const std::string &flowAsset) {
  if (_impl->sourceFlow == flowAsset)
    return;
  _impl->sourceFlow = flowAsset;
  notifyPropertyChanged("sourceFlow");
}
const std::string &PhProgramLayerComponent::sourceFlow() const {
  return _impl->sourceFlow;
}
std::string PhProgramLayerComponent::sourceFlowOptions() const {
  const auto *director = PhEngine::instance().findSubsystem<PhSceneDirector>();
  const std::string flows = director ? director->flowOptions() : std::string();
  // The leading blank is the empty id: whichever plays.
  return flows.empty() ? flows : "\n" + flows;
}

bool PhProgramLayerComponent::isChanging() const { return _impl->isChanging; }
PhScenePicture PhProgramLayerComponent::shownPicture() const {
  return _impl->shown.picture;
}
PhVector2f PhProgramLayerComponent::shownSize() const {
  return _impl->shownSize;
}

PhTextureResource *PhProgramLayerComponent::providedTexture() const {
  return _impl->isMixed ? _impl->mixed.get() : _impl->shown.texture();
}

PhRectf PhProgramLayerComponent::contentRect() const {
  const PhRectf whole(0.0f, 0.0f, 1.0f, 1.0f);
  const PhLayer *node = layer();
  const PhVector2f picture = _impl->shownSize;
  if (!node || _impl->isMixed || !_impl->shown.canvas ||
      !(picture.x() > 0.0f && picture.y() > 0.0f) ||
      !(node->size().x() > 0.0f && node->size().y() > 0.0f))
    return whole;
  // How wide the picture is for the layer, both of one height.
  const float across =
      picture.x() * node->size().y() / (picture.y() * node->size().x());
  if (across < 1.0f)
    return {(1.0f - across) * 0.5f, 0.0f, across, 1.0f};
  return {0.0f, (1.0f - 1.0f / across) * 0.5f, 1.0f, 1.0f / across};
}

PhVector2f PhProgramLayerComponent::preferredLayerSize() const {
  const PhLayer *node = layer();
  const PhLayer *parent = node ? node->parent() : nullptr;
  return parent ? parent->size() : PhVector2f{0.0f, 0.0f};
}

bool PhProgramLayerComponent::hasLiveContent() const {
  return _impl->isChanging || _impl->isAnother;
}

void PhProgramLayerComponent::onUpdateContent() {
  Impl &impl = *_impl;
  const PhLayer *node = layer();
  if (!node || !node->scene())
    return;
  if (!impl.viewer)
    impl.viewer = std::make_unique<PhProgramViewer>(node->scene()->id());
  impl.program = impl.viewer->look(impl.sourceFlow).value_or(PhProgram{});
  impl.seek(*node);
  std::vector<PhScenePicture> inHand;
  for (const Source &each : impl.sources)
    if (each.hasFrame())
      inHand.push_back(each.picture);
  // One that cannot be shown here is not waited for either.
  for (const PhScenePicture *picture : {&impl.program.on, &impl.program.next})
    if (!impl.find(*picture))
      inHand.push_back(*picture);
  impl.viewer->setInHand(std::move(inHand));

  const PhTextureResource *before = impl.shown.texture();
  const bool wasChanging = impl.isChanging;
  const Source *on = impl.find(impl.program.on);
  // ⚠️ One that is to be there and has nothing yet leaves the last as it was:
  // it was not waited for long enough, and a late picture is better than none.
  const bool isThere = !on || on->hasFrame();
  if (isThere)
    impl.shown = on ? *on : Source{};
  const PhTextureResource *shown = impl.shown.texture();
  const PhGpuTexture *gpu = shown ? shown->gpuTexture() : nullptr;
  impl.shownSize = gpu ? PhVector2f(static_cast<float>(gpu->width()),
                                    static_cast<float>(gpu->height()))
                       : PhVector2f(0.0f, 0.0f);
  impl.isChanging = isThere && impl.program.progress(PhShowClock::now()) < 1.0;
  impl.isAnother = shown != before || impl.isChanging != wasChanging;
  if (!impl.isChanging && (wasChanging || impl.isMixed))
    impl.releaseMix();
}

void PhProgramLayerComponent::renderOffscreen2d(PhGpuCommandBuffer &cb) {
  Impl &impl = *_impl;
  const PhLayer *node = layer();
  if (!impl.isChanging || !node)
    return;
  // Once per step, like a canvas: every view of it shows the same mix.
  const auto *scene = dynamic_cast<PhSceneComposite *>(node->scene());
  if (scene && impl.isMixed && impl.mixedEpoch == scene->renderEpoch())
    return;
  const int width = sideOf(node->size().x());
  const int height = sideOf(node->size().y());
  const PhGpuTextureFormat format = phLayerTargetFormat(scene);
  if (!impl.ensureTargets(width, height, format))
    return;

  const PhSceneChange &change = impl.program.change;
  const Source *on = impl.find(impl.program.on);
  impl.lay(cb, impl.find(impl.program.before), *impl.from);
  impl.lay(cb, on, *impl.to);

  PhTransitionLook look = change.look;
  look.pattern = nullptr;
  if (look.kind == PhTransition::Pattern && change.pattern) {
    if (impl.pattern.shared() != change.pattern)
      impl.pattern = PhLease(change.pattern);
    impl.pattern->update();
    look.pattern = impl.pattern->gpuTexture();
  }

  PhGpuColorTargetInfo color;
  color.texture = impl.mix.get();
  color.clearColor = kNothing;
  color.clear = true;
  color.store = true;
  if (!cb.beginRenderPass(&color, 1))
    return;
  cb.setViewport(
      {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)});
  cb.setScissor({0, 0, width, height});
  // The unit quad over all of it.
  PhMatrix4f whole = PhMatrix4f::Identity();
  whole(0, 0) = whole(1, 1) = 2.0f;
  whole(0, 3) = whole(1, 3) = -1.0f;
  const double progress = impl.program.progress(PhShowClock::now());
  impl.transition.draw(
      cb, whole, look, *impl.from, *impl.to, *impl.sampler,
      static_cast<float>(PhTween::ease(progress, change.easing)), 1.0f, format);
  cb.endRenderPass();

  // Where it came from: of the two, the one that stays.
  if (PhTextureResource *texture = on ? on->texture() : nullptr)
    if (const PhGpuTexture *gpu = texture->gpuTexture())
      impl.mix->setContentStamp(gpu->contentStamp());
  if (!impl.mixed)
    impl.mixed = PhLease(std::make_shared<PhCanvasTextureResource>());
  impl.mixed->publish(impl.mix);
  impl.isMixed = true;
  impl.mixedEpoch = scene ? scene->renderEpoch() : 0;
}

void PhProgramLayerComponent::onStop() { _impl->releaseMix(); }

void PhProgramLayerComponent::onUnload() {
  _impl->releaseMix();
  _impl->viewer.reset();
  _impl->program = {};
  _impl->sources.clear();
  _impl->shown = {};
  _impl->shownSize = {0.0f, 0.0f};
  _impl->isChanging = _impl->isAnother = false;
}

PH_REGISTRATION {
  PhType<PhProgramLayerComponent>("ProgramLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Program")
      .typeMeta(PhMeta::PresetCategory, "Output")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(PhMeta::ExclusiveRoles,
                phExclusiveRoles(PhTextureProvider2d::Role))
      .typeMeta(PhMeta::Description,
                "Shows what a Scene Flow has on, and the change from one state "
                "to the next as the Scene Transition between them says. Put it "
                "on the canvas that goes out, in a scene that is always on: "
                "the output then stays as the states come and go.")
      .method("sourceFlowOptions", &PhProgramLayerComponent::sourceFlowOptions)
      .meta(PhMeta::ReadOnly)
      .property("sourceFlow", &PhProgramLayerComponent::sourceFlow,
                &PhProgramLayerComponent::setSourceFlow)
      .meta(PhMeta::OptionsMethod, "sourceFlowOptions")
      .meta(PhMeta::Description,
            "The Scene Flow, by the id of its asset; empty for the one that "
            "plays.")
      .readOnlyProperty("isChanging", &PhProgramLayerComponent::isChanging)
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "Whether one state is taking over from another just now.");
}
