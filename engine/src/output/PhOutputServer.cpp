#include "PhOutputServer.hpp"
#include "PhAudioBus.hpp"
#include "PhAudioServer.hpp"
#include "PhCompositeWindow.hpp"
#include "PhDisplay.hpp"
#include "PhEngine.hpp"
#include "PhLayerCompositor.hpp"
#include "PhOutputSettings.hpp"
#include "PhReflection.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include "PhSettingsServer.hpp"
#include <algorithm>
#include <chrono>
#include <limits>

namespace {
// Output viewport ids live in a tagged high range so they never collide with
// the editor's viewport render requests on the same runtime.
constexpr uint64_t kOutputViewportTag = 0xACE0ull << 48;

// The built-in target: an SDL window, one per display.
constexpr const char *kWindowType = "window";

// One canvas going to one target, at one layout.
struct Output {
  uint64_t id = 0;
  // Empty for outputs created imperatively (tests, transient editor actions);
  // set to PhOutputConfig::name for the ones the settings own.
  std::string configName;
  std::string sceneId;
  std::string canvasId;
  uint64_t viewportId = 0;
  uint64_t lastFrameIndex = std::numeric_limits<uint64_t>::max();
  std::string targetKey;
  PhOutputLayout layout;
};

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

const PhOutputConfig *findConfig(const PhOutputSettings &settings,
                                 const std::string &name) {
  for (const auto &c : settings.outputs)
    if (c.name == name)
      return &c;
  return nullptr;
}

std::shared_ptr<PhSceneRuntime> runtimeFor(const std::string &sceneId) {
  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  return ss ? ss->getRuntimeForSceneId(sceneId) : nullptr;
}

// Register the canvas-output render request so the runtime produces this
// canvas's master-texture frame (size comes from the canvas). The frame is
// always a GPU texture: compositing is a render pass, so even a target that
// ends up sending pixels over the network composites first and reads back its
// own result.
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

// Params for a config on this machine: what the project says, plus where this
// machine puts it.
PhOutputTargetParams paramsFor(const PhOutputConfig &config,
                               const PhOutputBinding &binding) {
  PhOutputTargetParams params;
  params.title = config.targetName.empty() ? config.name : config.targetName;
  params.display = resolveDisplay(binding);
  params.fullscreen = binding.fullscreen;
  params.width = binding.width;
  params.height = binding.height;
  params.deviceId = binding.deviceId;
  return params;
}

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

  Output *findByConfigName(const std::string &name) {
    if (name.empty())
      return nullptr;
    for (auto &o : outputs)
      if (o.configName == name)
        return &o;
    return nullptr;
  }

  // Runtime scene ids of the last sync, so present() can notice a scene opening
  // or closing without asking the settings every frame.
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
  registerTargetType({kWindowType, "SDL Window", true},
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

std::string PhOutputServer::targetKeyFor(const PhOutputConfig &config,
                                         const PhOutputBinding &binding) const {
  const TargetType *type = _impl->findType(config.targetType);
  if (!type)
    return config.targetType + ":" + config.name;
  return keyForTarget(type->info, paramsFor(config, binding));
}

void PhOutputServer::syncFromSettings() {
  auto *settings = PhSettingsServer::section<PhOutputSettings>();
  if (!settings)
    return;
  auto *bindings = PhSettingsServer::section<PhOutputBindings>();
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!scenes)
    return;

  // Retire outputs the settings no longer describe, or whose scene closed.
  std::vector<uint64_t> stale;
  for (const auto &o : _impl->outputs) {
    if (o.configName.empty())
      continue; // not ours to reconcile
    const auto *config = findConfig(*settings, o.configName);
    if (!config || !config->enabled ||
        scenes->getSceneId(config->source.scene) != o.sceneId)
      stale.push_back(o.id);
  }
  for (uint64_t id : stale)
    removeOutput(id);

  for (const auto &config : settings->outputs) {
    if (!config.enabled || config.name.empty())
      continue;

    // Already running: the layout is the one thing that can change without
    // rebuilding anything, so take it live.
    if (auto *live = _impl->findByConfigName(config.name)) {
      live->layout = config.layout;
      continue;
    }

    // Not running. The usual reason is that its scene is not open yet, which is
    // not an error -- it will bind on a later sync.
    const std::string sceneId = scenes->getSceneId(config.source.scene);
    if (sceneId.empty() || config.source.objectId.empty())
      continue;

    const PhOutputBinding binding =
        bindings ? bindings->forOutput(config.name) : PhOutputBinding{};
    const uint64_t id =
        addOutput(sceneId, config.source.objectId, config.targetType,
                  paramsFor(config, binding), config.layout, config.audioBus);
    if (auto *added = _impl->findOutput(id))
      added->configName = config.name;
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
  // Scenes open and close while outputs wait to be bound to them; noticing that
  // is what makes an output survive its scene being closed and reopened.
  if (auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>()) {
    std::string signature;
    for (const auto &info : scenes->getSceneInfos())
      signature += info.id + ';';
    if (signature != _impl->sceneSignature) {
      _impl->sceneSignature = std::move(signature);
      syncFromSettings();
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
