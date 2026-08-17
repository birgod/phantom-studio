#include "PhOutputServer.hpp"
#include "PhAudioBus.hpp"
#include "PhAudioServer.hpp"
#include "PhCompositeWindow.hpp"
#include "PhDisplay.hpp"
#include "PhEngine.hpp"
#include "PhLayerCompositor.hpp"
#include "PhOutputBindings.hpp"
#include "PhReflection.hpp"
#include "PhResourceServer.hpp"
#include "PhSceneObjectDirectory.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include "PhSettingsServer.hpp"
#include "PhTextureResource.hpp"
#include <algorithm>
#include <chrono>
#include <limits>

namespace {
// Output viewport ids live in a tagged high range so they never collide with
// the editor's viewport render requests on the same runtime.
constexpr uint64_t kOutputViewportTag = 0xACE0ull << 48;

// The built-in target: an SDL window, one per display.
constexpr const char *kWindowType = "window";

// One canvas going to one target.
struct Output {
  uint64_t id = 0;
  // The layout scene canvas that declared this. Empty for outputs created
  // imperatively (tests, transient editor actions), which syncOutputs
  // therefore leaves alone.
  std::string canvasNodeId;
  std::string sceneId;
  std::string canvasId;
  uint64_t viewportId = 0;
  uint64_t lastFrameIndex = std::numeric_limits<uint64_t>::max();
  std::string targetKey;
  PhOutputLayout layout;
};

// One canvas in the layout scene that carries a PhOutputComponent2d: a target
// surface and the target it goes out through.
struct LayoutOutput {
  // Which open output scene declared it: two profiles can be open at once.
  std::string sceneId;
  std::string canvasId;
  // The canvas node's name: the window title, and the target group when the
  // component does not name one. Two canvases called the same thing meaning one
  // target with two layers is the intended reading, not a collision.
  std::string canvasName;
  std::string targetType;
  std::string targetName;
  std::string audioBus;
};

// What lastFrameIndex holds before anything has been shown.
constexpr uint64_t kNeverPresented = std::numeric_limits<uint64_t>::max();

struct TargetEntry {
  std::string key;
  std::unique_ptr<PhOutputTarget> target;
  // A target that carries sound reads one bus through this ring, on its own
  // thread and clock. Owned here so it outlives the target's use of it.
  std::unique_ptr<PhAudioTap> tap;
  std::string tapBus;
  // Last rate handed to the target, so it is told when it changes and not once
  // per frame.
  PhFrameRatio frameRate{0, 1};
};

struct TargetType {
  PhOutputTargetTypeInfo info;
  PhOutputTargetFactory factory;
};

// Which target instance an output lands on. Targets that occupy a screen group
// by display -- a second window on the same screen could never be presented
// anyway. Everything else groups by name, which is what a stream name or a
// device name is: two outputs naming the same stream mean one stream with two
// layers in it.
std::string keyForTarget(const PhOutputTargetTypeInfo &info,
                         const PhOutputTargetParams &params) {
  if (info.usesDisplay)
    return info.type + ":" + std::to_string(params.display);
  return info.type + ":" + params.title;
}

std::shared_ptr<PhSceneRuntime> runtimeFor(const std::string &sceneId) {
  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  return ss ? ss->getRuntimeForSceneId(sceneId) : nullptr;
}

// Which display a binding means *now*. The stored id is only valid within the
// run that wrote it, so the name decides whenever the two disagree: a display
// list can be renumbered by a reboot or a cable, and an output that was put on
// the projector has to come back on the projector.
uint32_t resolveDisplay(const PhOutputBinding &binding) {
  if (binding.display == 0 && binding.displayName.empty())
    return 0;

  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  if (binding.displayName.empty()) {
    for (const auto &d : displays)
      if (d.id == binding.display)
        return d.id;
    return 0; // that screen is gone; primary is the honest answer
  }

  // The id still names the same screen: nothing moved.
  for (const auto &d : displays)
    if (d.id == binding.display && d.name == binding.displayName)
      return d.id;
  // It does not, so go by name.
  for (const auto &d : displays)
    if (d.name == binding.displayName)
      return d.id;
  return 0;
}

// What one scene currently declares. Read from the runtime's published
// object directory rather than the scene tree: only the owning runtime thread
// may touch the objects, and the directory is exactly the readonly view of them
// that crosses that boundary.
std::vector<LayoutOutput> collectScreens(const PhSceneRuntime &runtime,
                                         const std::string &sceneId) {
  std::vector<LayoutOutput> out;
  auto directory = runtime.latestObjectDirectory();
  if (!directory)
    return out;

  auto stringProperty = [](const PhSceneObjectDirectoryEntry &entry,
                           const char *name) -> std::string {
    auto it = entry.propertyValues.find(name);
    return it == entry.propertyValues.end() ? std::string()
                                            : it->second.toString();
  };

  for (const auto &entry : directory->objects) {
    if (entry.typeName != "OutputComponent2d" || !entry.active ||
        entry.parentId.empty())
      continue;
    // A node that has been switched off still draws -- you can lay it out --
    // but nothing is sent.
    if (auto it = entry.propertyValues.find("outputEnabled");
        it != entry.propertyValues.end() && !it->second.toBool())
      continue;

    LayoutOutput screen;
    screen.sceneId = sceneId;
    screen.canvasId = entry.parentId;
    if (const auto *node = directory->findObject(entry.parentId))
      screen.canvasName = node->name;
    screen.targetType = stringProperty(entry, "targetType");
    screen.targetName = stringProperty(entry, "targetName");
    screen.audioBus = stringProperty(entry, "audioBus");
    if (screen.targetType.empty())
      screen.targetType = kWindowType;
    out.push_back(std::move(screen));
  }
  return out;
}

// Every output node of every open 2D scene. There is no setting naming an
// active one: the scene you open is the one that goes out, which also puts the
// choice on the right side of the settings split -- which rig this machine is
// driving is a fact about this machine, and the session already records which
// scenes are open.
std::vector<LayoutOutput> collectOpenScreens() {
  std::vector<LayoutOutput> out;
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!scenes)
    return out;
  for (const auto &info : scenes->getSceneInfos()) {
    if (info.type != PhScene::SceneType::Scene2D)
      continue;
    auto runtime = scenes->getRuntimeForSceneId(info.id);
    if (!runtime)
      continue;
    for (auto &screen : collectScreens(*runtime, info.id))
      out.push_back(std::move(screen));
  }
  return out;
}

// Register the canvas-output render request so the runtime produces this
// canvas's master-texture frame (size comes from the canvas). The frame is
// always a GPU texture: compositing is a render pass, so even a target that
// ends up sending pixels over the network composites first and reads back its
// own result.
void addCanvasRenderRequest(PhSceneRuntime &runtime, uint64_t viewportId,
                            const std::string &canvasId) {
  PhSceneRenderRequest request;
  request.viewportId = viewportId;
  request.width = 1;
  request.height = 1;
  request.editorView = false;
  request.enabled = true;
  request.canvasId = canvasId;
  runtime.setRenderRequest(std::move(request));
}
} // namespace

struct PhOutputServer::Impl {
  std::vector<Output> outputs;
  std::vector<TargetEntry> targets;
  std::vector<TargetType> types;
  // One compositor for every target: the pipeline cache is shared, and a target
  // that comes and goes does not rebuild it.
  PhLayerCompositor compositor;
  uint64_t nextId = 1;

  const TargetType *findType(const std::string &type) const {
    for (const auto &t : types)
      if (t.info.type == type)
        return &t;
    return nullptr;
  }

  Output *findOutput(uint64_t id) {
    for (auto &o : outputs)
      if (o.id == id)
        return &o;
    return nullptr;
  }

  Output *findByCanvasNodeId(const std::string &nodeId) {
    if (nodeId.empty())
      return nullptr;
    for (auto &o : outputs)
      if (o.canvasNodeId == nodeId)
        return &o;
    return nullptr;
  }

  // The screens declared at the last sync, so present() notices a screen being
  // added or an output scene opening without rebuilding anything each frame.
  std::string sceneSignature;

  // Only used when no playback device is open and the frame loop has to pace
  // the mixer itself.
  std::chrono::steady_clock::time_point lastAudioTick{};
  std::vector<float> audioScratch;

  // Drop targets no output references anymore.
  void pruneTargets();
};

PhOutputServer::PhOutputServer() : _impl(std::make_unique<Impl>()) {}
PhOutputServer::~PhOutputServer() { clear(); }

bool PhOutputServer::initialize() {
  // The built-in window target. Plugins register theirs the same way, so
  // nothing here knows which types exist.
  // 1280x720 rather than the screen's own size: a window is the target you
  // reach for while rigging, and one that opened full-screen-sized would cover
  // the editor it was made from.
  registerTargetType({kWindowType, "SDL Window", true, 1280, 720},
                     [](const PhOutputTargetParams &params) {
                       return std::make_unique<PhCompositeWindow>(params);
                     });
  return true;
}

void PhOutputServer::finalize() { clear(); }

void PhOutputServer::registerTargetType(const PhOutputTargetTypeInfo &info,
                                        PhOutputTargetFactory factory) {
  if (info.type.empty() || !factory)
    return;
  std::erase_if(_impl->types,
                [&](const TargetType &t) { return t.info.type == info.type; });
  _impl->types.push_back({info, std::move(factory)});
}

void PhOutputServer::unregisterTargetType(const std::string &type) {
  // Outputs on this type go with it: their factory is about to be unmapped.
  const std::string prefix = type + ":";
  std::vector<uint64_t> orphaned;
  for (const auto &o : _impl->outputs)
    if (o.targetKey.compare(0, prefix.size(), prefix) == 0)
      orphaned.push_back(o.id);
  for (uint64_t id : orphaned)
    removeOutput(id);
  std::erase_if(_impl->types,
                [&](const TargetType &t) { return t.info.type == type; });
}

std::vector<PhOutputTargetTypeInfo> PhOutputServer::getTargetTypes() const {
  std::vector<PhOutputTargetTypeInfo> infos;
  infos.reserve(_impl->types.size());
  for (const auto &t : _impl->types)
    infos.push_back(t.info);
  return infos;
}

size_t PhOutputServer::outputCount() const { return _impl->outputs.size(); }

std::vector<PhOutputInfo> PhOutputServer::getOutputs() const {
  std::vector<PhOutputInfo> infos;
  infos.reserve(_impl->outputs.size());
  for (const auto &o : _impl->outputs) {
    std::string desc;
    for (const auto &t : _impl->targets)
      if (t.key == o.targetKey && t.target)
        desc = t.target->describe();
    infos.push_back({o.id, o.sceneId, o.canvasId, std::move(desc)});
  }
  return infos;
}

namespace {
// Give a target its sound, if it takes any. The tap is attached to the bus the
// output names (empty = the master mix, i.e. what the speakers get); the mixer
// writes it once per block and the target drains it on its own clock.
void attachAudio(TargetEntry &entry, const std::string &audioBus) {
  if (!entry.target || !entry.target->caps().acceptsAudio)
    return;
  auto *audio = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  if (!audio)
    return;
  PhAudioBus *bus =
      audioBus.empty() ? audio->masterBus() : audio->bus(audioBus);
  if (!bus)
    return;

  entry.tap =
      std::make_unique<PhAudioTap>(audio->sampleRate(), audio->channels());
  entry.tapBus = audioBus;
  bus->addTap(entry.tap.get());
  audio->busChanged();
  entry.target->setAudioTap(entry.tap.get());
}

// Take a target's tap back off its bus before the tap dies.
void detachAudio(TargetEntry &entry) {
  if (!entry.tap)
    return;
  if (auto *audio = PhEngine::getInstance().getSubsystem<PhAudioServer>()) {
    PhAudioBus *bus =
        entry.tapBus.empty() ? audio->masterBus() : audio->getBus(entry.tapBus);
    if (bus)
      bus->removeTap(entry.tap.get());
    audio->busChanged();
  }
  if (entry.target)
    entry.target->setAudioTap(nullptr);
  entry.tap.reset();
}
} // namespace

void PhOutputServer::Impl::pruneTargets() {
  std::erase_if(targets, [&](TargetEntry &t) {
    const bool used =
        std::any_of(outputs.begin(), outputs.end(),
                    [&](const Output &o) { return o.targetKey == t.key; });
    if (!used) {
      detachAudio(t);
      if (t.target)
        t.target->close();
    }
    return !used;
  });
}

uint64_t PhOutputServer::addOutput(const std::string &sceneId,
                                   const std::string &canvasId,
                                   const std::string &targetType,
                                   const PhOutputTargetParams &params,
                                   const PhOutputLayout &layout,
                                   const std::string &audioBus) {
  if (sceneId.empty() || canvasId.empty())
    return 0;
  const TargetType *type = _impl->findType(targetType);
  if (!type)
    return 0;
  auto runtime = runtimeFor(sceneId);
  if (!runtime)
    return 0;

  // Find or create the target this output shares.
  const std::string key = keyForTarget(type->info, params);
  bool haveTarget =
      std::any_of(_impl->targets.begin(), _impl->targets.end(),
                  [&](const TargetEntry &t) { return t.key == key; });
  if (!haveTarget) {
    auto target = type->factory(params);
    if (!target || !target->open())
      return 0;
    TargetEntry entry;
    entry.key = key;
    entry.target = std::move(target);
    attachAudio(entry, audioBus);
    _impl->targets.push_back(std::move(entry));
  }

  Output output;
  output.id = _impl->nextId++;
  output.sceneId = sceneId;
  output.canvasId = canvasId;
  output.viewportId = kOutputViewportTag | output.id;
  output.targetKey = key;
  output.layout = layout;
  addCanvasRenderRequest(*runtime, output.viewportId, canvasId);
  _impl->outputs.push_back(std::move(output));
  return _impl->outputs.back().id;
}

void PhOutputServer::setOutputLayout(uint64_t outputId,
                                     const PhOutputLayout &layout) {
  if (auto *o = _impl->findOutput(outputId))
    o->layout = layout;
}

void PhOutputServer::setOutputCrop(uint64_t outputId, float x, float y, float w,
                                   float h) {
  if (auto *o = _impl->findOutput(outputId)) {
    o->layout.cropX = x;
    o->layout.cropY = y;
    o->layout.cropW = w;
    o->layout.cropH = h;
  }
}

void PhOutputServer::setOutputDstRect(uint64_t outputId, float x, float y,
                                      float w, float h) {
  if (auto *o = _impl->findOutput(outputId)) {
    o->layout.dstX = x;
    o->layout.dstY = y;
    o->layout.dstW = w;
    o->layout.dstH = h;
  }
}

void PhOutputServer::setOutputBlend(uint64_t outputId,
                                    const PhEdgeBlend &blend) {
  if (auto *o = _impl->findOutput(outputId))
    o->layout.blend = blend;
}

PhOutputLayout PhOutputServer::getOutputLayout(uint64_t outputId) const {
  if (auto *o = _impl->findOutput(outputId))
    return o->layout;
  return {};
}

void PhOutputServer::removeOutput(uint64_t outputId) {
  auto it = std::find_if(_impl->outputs.begin(), _impl->outputs.end(),
                         [&](const Output &o) { return o.id == outputId; });
  if (it == _impl->outputs.end())
    return;
  if (auto runtime = runtimeFor(it->sceneId))
    runtime->removeRenderRequest(it->viewportId);
  _impl->outputs.erase(it);
  _impl->pruneTargets();
}

void PhOutputServer::clear() {
  for (auto &output : _impl->outputs)
    if (auto runtime = runtimeFor(output.sceneId))
      runtime->removeRenderRequest(output.viewportId);
  _impl->outputs.clear();
  for (auto &t : _impl->targets) {
    detachAudio(t);
    if (t.target)
      t.target->close();
  }
  _impl->targets.clear();
  // After the targets, before the device: the compositor's pipelines outlive
  // any one target but not the GPU.
  _impl->compositor.invalidate();
}

void PhOutputServer::syncOutputs() {
  auto *bindings = PhSettingsServer::section<PhOutputBindings>();

  // Every screen of every open output scene. Closing a profile retires its
  // outputs; opening another one raises them. Nothing names an active profile,
  // because "which venue this machine is at" is not a project decision.
  //
  // The master switch works by producing no screens at all, so turning output
  // off closes the windows rather than freezing the last frame in them --
  // otherwise "off" would still look like a running show from the audience.
  const std::vector<LayoutOutput> screens =
      (bindings && !bindings->outputEnabled) ? std::vector<LayoutOutput>{}
                                             : collectOpenScreens();

  // Retire outputs no longer declared, or whose scene closed.
  std::vector<uint64_t> stale;
  for (const auto &o : _impl->outputs) {
    if (o.canvasNodeId.empty())
      continue; // created imperatively; not ours to reconcile
    const bool stillDeclared =
        std::any_of(screens.begin(), screens.end(), [&](const LayoutOutput &s) {
          return s.canvasId == o.canvasNodeId && s.sceneId == o.sceneId;
        });
    if (!stillDeclared)
      stale.push_back(o.id);
  }
  for (uint64_t id : stale)
    removeOutput(id);

  // A screen is a target surface: the whole of it goes to the whole of the
  // target, because placement is the sources laid out on it.
  for (const auto &screen : screens) {
    if (_impl->findByCanvasNodeId(screen.canvasId))
      continue;
    // The binding is keyed on the node id so that renaming a screen does not
    // move the show to another display; the name is only what the window is
    // called and how targets group.
    const PhOutputBinding binding =
        bindings ? bindings->forOutput(screen.canvasId) : PhOutputBinding{};
    PhOutputTargetParams params;
    params.title =
        screen.targetName.empty()
            ? (screen.canvasName.empty() ? screen.canvasId : screen.canvasName)
            : screen.targetName;
    params.display = resolveDisplay(binding);
    params.fullscreen = binding.fullscreen;
    params.width = binding.width;
    params.height = binding.height;
    params.deviceId = binding.deviceId;

    const uint64_t id =
        addOutput(screen.sceneId, screen.canvasId, screen.targetType, params,
                  PhOutputLayout{}, screen.audioBus);
    if (auto *added = _impl->findOutput(id))
      added->canvasNodeId = screen.canvasId;
  }
}

// Keep the mix moving when nothing else does.
//
// Normally the open playback device pulls the mixer on its own clock. A machine
// with no sound card still has to produce audio for a stream, so the frame loop
// takes over -- paced by wall time, because there is no other clock to follow.
// Its output goes nowhere: the point is the taps the render fills on the way.
void PhOutputServer::driveAudioIfUnclocked() {
  auto *audio = PhEngine::getInstance().getSubsystem<PhAudioServer>();
  if (!audio || audio->isDeviceOpen())
    return;
  const bool wanted =
      std::any_of(_impl->targets.begin(), _impl->targets.end(),
                  [](const TargetEntry &t) { return t.tap != nullptr; });
  if (!wanted)
    return;

  const auto now = std::chrono::steady_clock::now();
  if (_impl->lastAudioTick.time_since_epoch().count() == 0) {
    _impl->lastAudioTick = now;
    return;
  }
  const double elapsed =
      std::chrono::duration<double>(now - _impl->lastAudioTick).count();
  _impl->lastAudioTick = now;

  const int channels = audio->channels();
  const int frames = std::min(static_cast<int>(elapsed * audio->sampleRate()),
                              audio->sampleRate() / 4);
  if (frames <= 0 || channels <= 0)
    return;

  _impl->audioScratch.assign(static_cast<size_t>(frames) * channels, 0.0f);
  audio->renderMix(_impl->audioScratch.data(), frames, channels);
}

void PhOutputServer::present() {
  // Output scenes open and close, and screens are added to and removed from
  // them, while outputs wait to be bound. Noticing both is what makes a screen
  // appear the moment it is created and survive its scene closing and
  // reopening. Only output scenes are walked, and they are small.
  {
    std::string signature;
    for (const auto &screen : collectOpenScreens())
      signature += screen.sceneId + '/' + screen.canvasId + ';';
    if (signature != _impl->sceneSignature) {
      _impl->sceneSignature = std::move(signature);
      syncOutputs();
    }
  }

  driveAudioIfUnclocked();

  std::vector<uint64_t> toRemove;

  for (auto &entry : _impl->targets) {
    if (!entry.target)
      continue;
    if (entry.target->closeRequested()) {
      for (auto &o : _impl->outputs)
        if (o.targetKey == entry.key)
          toRemove.push_back(o.id);
      continue;
    }

    // Gather this target's layers, and present only when one of them changed --
    // a still canvas costs nothing.
    std::vector<PhCompositeLayer> layers;
    bool changed = false;
    // Frames reach this target as fast as its fastest source publishes them,
    // which is the rate it should be declaring downstream.
    PhFrameRatio frameRate{0, 1};
    for (auto &o : _impl->outputs) {
      if (o.targetKey != entry.key)
        continue;
      auto runtime = runtimeFor(o.sceneId);
      if (!runtime)
        continue;
      // Compared by cross-multiplication: two ratios are ordered without
      // turning either into the floating-point number it is not.
      const PhFrameRatio candidate = runtime->getTargetFrameRatio();
      if (candidate.denominator > 0 &&
          static_cast<int64_t>(candidate.numerator) * frameRate.denominator >
              static_cast<int64_t>(frameRate.numerator) * candidate.denominator)
        frameRate = candidate;
      auto frame = runtime->latestGpuFrame(o.viewportId);
      if (!frame || !frame->isValid())
        continue;
      if (frame->frameIndex != o.lastFrameIndex) {
        changed = true;
        o.lastFrameIndex = frame->frameIndex;
      }
      PhCompositeLayer layer;
      layer.texture = frame->texture.get();
      layer.srcX = o.layout.cropX;
      layer.srcY = o.layout.cropY;
      layer.srcW = o.layout.cropW;
      layer.srcH = o.layout.cropH;
      layer.dstX = o.layout.dstX;
      layer.dstY = o.layout.dstY;
      layer.dstW = o.layout.dstW;
      layer.dstH = o.layout.dstH;
      layer.blend = o.layout.blend;
      layers.push_back(layer);
    }
    if (frameRate.numerator > 0 &&
        (frameRate.numerator != entry.frameRate.numerator ||
         frameRate.denominator != entry.frameRate.denominator)) {
      entry.frameRate = frameRate;
      entry.target->setFrameRate(frameRate);
    }
    if (changed && !layers.empty())
      entry.target->present(_impl->compositor, layers);
  }

  for (uint64_t id : toRemove)
    removeOutput(id);
}

PH_REGISTRATION {
  PhType<PhOutputServer>("OutputServer")
      .module("Output")
      .base_class<PhSubsystem>()
      .method("outputCount", &PhOutputServer::outputCount)
      .method("removeOutput", &PhOutputServer::removeOutput)
      .params({"outputId"})
      .method("clear", &PhOutputServer::clear)
      .method("present", &PhOutputServer::present);
}
