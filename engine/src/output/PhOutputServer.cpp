#include "output/PhOutputServer.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioBus.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhLog.hpp"
#include "core/PhShowClock.hpp"
#include "device/sensor/PhSensors.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "network/PhShowGroupSettings.hpp"
#include "os/PhThread.hpp"
#include "output/PhCompositeWindow.hpp"
#include "output/PhDisplayClock.hpp"
#include "output/PhOutputBindings.hpp"
#include "output/PhOutputTarget.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhOutputCompositor.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/output/PhOutputResource.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneDirector.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_set>

#include <SDL3/SDL.h>

namespace {
// Output viewport ids live in a tagged high range so they never collide with
// the editor's viewport render requests on the same runtime.
constexpr uint64_t kOutputViewportTag = 0xACE0ull << 48;

// The property on PhOutputLayerComponent that names the device.
constexpr const char *kTargetProperty = "target";

// What PhOutputStats is worked out from, kept as running sums.
struct StatsAccumulator {
  uint64_t shown = 0;
  double latencySum = 0.0;
  double latencyMax = 0.0;
  double handoverSum = 0.0;
  uint64_t repeated = 0;
  uint64_t skipped = 0;
  uint64_t dropped = 0;
  int64_t lastFrameNs = 0; // how long a frame was as the last one was shown
  uint64_t retried = 0;
  int64_t lastShownNs = 0;
  uint64_t intervals = 0;
  double intervalSum = 0.0;
  double intervalSquares = 0.0;
  double intervalMax = 0.0;
  std::string originSceneId;
  uint64_t originStep = 0;
  // By the display's refresh (PhDisplayClock).
  double refreshHz = 0.0;
  uint64_t onDisplay = 0;
  uint64_t refreshesRepeated = 0;
  uint64_t neverShown = 0;
  double marginSum = 0.0;
  double marginMin = 0.0;
  int64_t lastBlankNs = 0;

  // The refresh that shows a frame handed over at `nowNs`: whether it is the
  // one after the last frame's, and how much room the frame had.
  void onRefresh(PhDisplayClock &clock, int64_t nowNs) {
    if (!clock.locked())
      return;
    const int64_t blank = clock.nextBlank(nowNs);
    const double margin = static_cast<double>(blank - nowNs) * 1e-6;
    marginMin = onDisplay == 0 ? margin : std::min(marginMin, margin);
    marginSum += margin;
    ++onDisplay;
    if (lastBlankNs != 0) {
      const int64_t refreshes =
          std::llround(static_cast<double>(blank - lastBlankNs) /
                       static_cast<double>(clock.periodNs()));
      if (refreshes == 0)
        ++neverShown; // the frame before was replaced before it was shown
      else if (refreshes > 1)
        refreshesRepeated += static_cast<uint64_t>(refreshes - 1);
    }
    lastBlankNs = blank;
    refreshHz = clock.refreshHz();
  }

  // One output frame handed over at `nowNs`, made from `stamp`. `frameNs`: how
  // long a frame of its scene is while that plays, 0 otherwise.
  void shownFrame(const PhFrameStamp &stamp, int64_t nowNs, int64_t frameNs) {
    constexpr double kMs = 1e-6;
    ++shown;
    if (stamp.isValid()) {
      const double latency =
          static_cast<double>(nowNs - stamp.originTimeNs) * kMs;
      latencySum += latency;
      latencyMax = std::max(latencyMax, latency);
      handoverSum += static_cast<double>(nowNs - stamp.timeNs) * kMs;
      // The same origin frame again is a repeat; a gap in its steps is origin
      // frames that never reached this output.
      if (stamp.originSceneId == originSceneId && shown > 1) {
        if (stamp.originStep == originStep)
          ++repeated;
        else if (stamp.originStep > originStep + 1)
          skipped += stamp.originStep - originStep - 1;
      }
      originSceneId = stamp.originSceneId;
      originStep = stamp.originStep;
    }
    if (lastShownNs != 0 && frameNs > 0 && lastFrameNs > 0) {
      const int64_t frames =
          std::llround(static_cast<double>(nowNs - lastShownNs) /
                       static_cast<double>(frameNs));
      if (frames > 1)
        dropped += static_cast<uint64_t>(frames - 1);
    }
    lastFrameNs = frameNs;
    if (lastShownNs != 0) {
      const double interval = static_cast<double>(nowNs - lastShownNs) * kMs;
      ++intervals;
      intervalSum += interval;
      intervalSquares += interval * interval;
      intervalMax = std::max(intervalMax, interval);
    }
    lastShownNs = nowNs;
  }
};

// How long a frame of `runtime`'s scene is while it plays; 0 while it does not.
int64_t playingFrameNs(const PhSceneRuntime &runtime,
                       const PhFrameRatio &ratio) {
  if (ratio.numerator <= 0 ||
      runtime.lifecycleSnapshot().sceneState != PhScene::SceneState::Running)
    return 0;
  return 1'000'000'000ll * ratio.denominator / ratio.numerator;
}

// One canvas going to one target.
struct Output {
  uint64_t id = 0;
  // The PhOutputLayerComponent that declared this. Empty for outputs created
  // imperatively (tests, transient editor actions), which syncOutputs
  // therefore leaves alone. The component and not the canvas: one canvas can
  // go out through several devices.
  std::string componentId;
  std::string sceneId;
  std::string canvasId;
  uint64_t viewportId = 0;
  uint64_t lastFrameIndex = std::numeric_limits<uint64_t>::max();
  // The output resource's asset id: the target's identity, so two outputs
  // pointing at one device land on one target without agreeing on a name.
  std::string targetId;
  // What the target was built from, both halves of it. A resource whose
  // properties were edited bumps its version; the binding carries no version,
  // so it is compared as it stands.
  //
  // ⚠️ The binding has to be here. Targets are keyed by the device asset, so
  // moving an output to another screen changes nothing about the key -- and
  // without this the window would stay where it was opened, which is exactly
  // what "Send to Display" looks like when it silently does nothing.
  uint64_t builtVersion = 0;
  PhOutputBinding builtBinding;
  PhOutputLayout layout;
  StatsAccumulator stats;
};

// One PhOutputLayerComponent on a canvas: the canvas and the device it goes out
// through.
struct LayoutOutput {
  // Which open scene declared it: two shows can be open at once.
  std::string sceneId;
  std::string componentId;
  std::string canvasId;
  // The output resource this points at. A screen with none is not a
  // destination yet, so it is skipped rather than defaulted -- guessing would
  // put an unrigged surface on a display.
  std::string targetId;
  PhOutputSignal signal = PhOutputSignal::Picture;
};

// One still copy of a canvas whose outputs have to agree: a fill and its key.
//
// ⚠️ A canvas is read live, and each device is composited under its own hold of
// the GPU lock. Between two of them the scene can draw, and the fill of one
// frame would go out with the key of the next: at the edge of anything moving,
// the keyer punches a hole a frame off the picture. So the frame is copied once
// for each pass over the targets, and all of a canvas's outputs read the copy.
// Devices presented on different threads (a window, a card) take a copy each.
struct CanvasCopy {
  std::shared_ptr<PhGpuTexture> texture;
  int64_t sourceTimeNs = 0; // the stamp of the picture copied
  PhFrameStamp stamp;
  uint64_t version = 0;
  uint64_t pass = 0;
};

// What lastFrameIndex holds before anything has been shown.
constexpr uint64_t kNeverPresented = std::numeric_limits<uint64_t>::max();

struct TargetEntry {
  // The output resource's asset id.
  std::string key;
  // Shared so the output worker can finish presenting a selfSynchronized
  // target after letting go of the server lock, even if the main thread drops
  // the entry meanwhile. It is always closed on the main thread first; the
  // worker's copy only ever outlives a closed target.
  std::shared_ptr<PhOutputTarget> target;
  // Set when this target took over a screen, so a second device pointed at the
  // same display can be refused rather than opening a window that could never
  // present.
  uint32_t display = 0;
  bool occupiesDisplay = false;
  // A target that carries sound reads one bus through this ring, on its own
  // thread and clock. Owned here so it outlives the target's use of it.
  std::unique_ptr<PhAudioTap> tap;
  std::string tapBus;
  // Last rate handed to the target, so it is told when it changes and not once
  // per frame.
  PhFrameRatio frameRate{0, 1};
  // Likewise the timecode it reads.
  std::shared_ptr<PhTimecodeSensor> timecode;
  // Where the last composite put each canvas, for a click on the window to be
  // traced back (locateWindowPoint). The layers without their textures.
  struct Placed {
    PhOutputFeed layer;
    float sourceWidth = 0.0f;
    float sourceHeight = 0.0f;
    std::string sceneId;
    std::string canvasId;
  };
  std::vector<Placed> placed;
};

std::shared_ptr<PhSceneRuntime> runtimeFor(const std::string &sceneId) {
  return PhEngine::instance()
      .getSubsystem<PhSceneServer>()
      .findRuntimeForSceneId(sceneId);
}

// A canvas that stands still goes by the scene its picture began in: it is
// drawn again for that one's pictures alone, and for none when that is late.
int64_t playingFrameNs(const PhSceneRuntime &runtime, const PhFrameRatio &ratio,
                       const PhFrameStamp &stamp) {
  if (const int64_t own = playingFrameNs(runtime, ratio))
    return own;
  if (stamp.originSceneId.empty() || stamp.originSceneId == stamp.sceneId)
    return 0;
  const auto origin = runtimeFor(stamp.originSceneId);
  return origin ? playingFrameNs(*origin, origin->targetFrameRatio()) : 0;
}

// What this machine says about an output device: which screen or card fills
// its role, and how it sits here. Unbound is a legitimate answer, not a missing
// entry -- primary display, windowed.
//
PhOutputBinding bindingFor(const std::string &resourceId) {
  auto *bindings = PhSettingsServer::section<PhOutputBindings>();
  return bindings ? bindings->forTarget(resourceId) : PhOutputBinding{};
}

// The device asset an output points at, or null when it has been deleted --
// which is a state to survive, not an error: the scene keeps its reference so
// undoing the delete restores the output.
std::shared_ptr<PhOutputResource> resourceFor(const std::string &resourceId) {
  return std::dynamic_pointer_cast<PhOutputResource>(
      PhEngine::instance().getSubsystem<PhResourceServer>().findById(
          resourceId));
}

// What one scene currently declares. Read from the runtime's published
// object directory rather than the scene tree: only the owning runtime thread
// may touch the objects, and the directory is exactly the readonly view of them
// that crosses that boundary.
//
// The device comes from the entry's resource references, which is the same
// readonly view of "what asset does this property point at" that the property
// panel and the asset browser read -- there is no second way to ask.
std::vector<LayoutOutput> collectScreens(const PhSceneRuntime &runtime,
                                         const std::string &sceneId) {
  std::vector<LayoutOutput> out;
  auto directory = runtime.latestObjectDirectory();
  if (!directory)
    return out;

  // An output means "send the canvas on this node", so one on a node without
  // a canvas has nothing to send.
  std::unordered_set<std::string> canvases;
  for (const auto &entry : directory->objects)
    if (entry.typeName == "CanvasLayerComponent")
      canvases.insert(entry.parentId);

  for (const auto &entry : directory->objects) {
    if (entry.typeName != "OutputLayerComponent" || !entry.active ||
        !canvases.contains(entry.parentId))
      continue;
    // Switched off: the canvas draws as always, but nothing is sent.
    if (auto it = entry.propertyValues.find("outputEnabled");
        it != entry.propertyValues.end() && !it->second.toBool())
      continue;

    LayoutOutput screen;
    if (auto it = entry.propertyValues.find("signal");
        it != entry.propertyValues.end())
      screen.signal = static_cast<PhOutputSignal>(it->second.toInt32());
    screen.sceneId = sceneId;
    screen.componentId = entry.id;
    screen.canvasId = entry.parentId;
    for (const auto &ref : entry.resourceReferences)
      if (ref.propertyName == kTargetProperty)
        screen.targetId = ref.resourceId;
    // Pointed at nothing: a surface being rigged, not a destination.
    if (screen.targetId.empty())
      continue;
    out.push_back(std::move(screen));
  }
  return out;
}

// Every output of every open 2D scene. There is no setting naming an active
// one: the scene you open is the one that goes out, which also puts the choice
// on the right side of the settings split -- which rig this machine is driving
// is a fact about this machine, and the session already records which scenes
// are open. Only a scene of a Scene Flow that plays waits until it is its turn
// (PhSceneDirector).
std::vector<LayoutOutput> collectOpenScreens() {
  std::vector<LayoutOutput> out;
  const std::string here = phShowMachineName();
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  const auto *director = PhEngine::instance().findSubsystem<PhSceneDirector>();
  for (const auto &info : scenes.sceneInfos()) {
    if (info.type != PhScene::SceneType::SceneComposite ||
        (director && director->isOffAir(info.id)))
      continue;
    auto runtime = scenes.findRuntimeForSceneId(info.id);
    if (!runtime)
      continue;
    for (auto &screen : collectScreens(*runtime, info.id)) {
      // One that is another machine's of the show. A machine with no name
      // shows them all: it is where the show is made.
      const auto device = resourceFor(screen.targetId);
      if (device && !here.empty() && !device->machine().empty() &&
          device->machine() != here)
        continue;
      out.push_back(std::move(screen));
    }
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
  mutable std::recursive_mutex mutex;
  std::jthread presentationThread;
  std::vector<Output> outputs;
  std::vector<TargetEntry> targets;
  // One compositor for every target: the pipeline cache is shared, and a target
  // that comes and goes does not rebuild it.
  PhOutputCompositor compositor;
  uint64_t nextId = 1;
  std::map<std::pair<std::string, std::string>, CanvasCopy> canvasCopies;
  uint64_t presentPass = 0;

  // A frame of this output's canvas as a copy that holds still, when the canvas
  // has outputs that have to agree. Otherwise the frame as it came. Called with
  // the server lock held; takes the GPU lock itself unless told it is held.
  std::shared_ptr<const PhSceneRenderGpuFrame>
  agreedFrame(const Output &output,
              std::shared_ptr<const PhSceneRenderGpuFrame> frame) {
    const bool split =
        std::any_of(outputs.begin(), outputs.end(), [&](const Output &o) {
          return o.sceneId == output.sceneId && o.canvasId == output.canvasId &&
                 o.layout.signal != PhOutputSignal::Picture;
        });
    if (!split)
      return frame;
    CanvasCopy &copy = canvasCopies[{output.sceneId, output.canvasId}];
    if (copy.pass != presentPass) {
      copy.pass = presentPass;
      copyCanvas(copy, *frame);
    }
    if (!copy.texture)
      return frame;
    auto agreed = std::make_shared<PhSceneRenderGpuFrame>(*frame);
    agreed->texture = copy.texture;
    agreed->frameIndex = copy.version;
    agreed->stamp = copy.stamp;
    return agreed;
  }

  void copyCanvas(CanvasCopy &copy, const PhSceneRenderGpuFrame &frame) {
    auto *device = PhEngine::instance().getSubsystem<PhGpuServer>().device();
    if (!device)
      return;
    std::lock_guard gpuLock(PhGpuServer::renderMutex());
    // Under the lock: nothing can draw the canvas between these two lines.
    const PhFrameStamp stamp = frame.texture->contentStamp();
    // Same format as the canvas, so it holds what the canvas holds (linear
    // light for an HDR scene) and the compositor converts it the same way.
    const bool matches = copy.texture &&
                         copy.texture->width() == frame.texture->width() &&
                         copy.texture->height() == frame.texture->height() &&
                         copy.texture->format() == frame.texture->format();
    if (matches && copy.sourceTimeNs == stamp.timeNs && stamp.isValid())
      return;
    if (!matches) {
      std::shared_ptr<PhGpuTexture> texture = device->newTexture();
      texture->setType(PhGpuTextureType::Texture2D);
      texture->setFormat(frame.texture->format());
      texture->setUsage(PhGpuTextureUsage::ColorTarget |
                        PhGpuTextureUsage::Sampler);
      texture->setSize(frame.texture->width(), frame.texture->height());
      texture->setMipLevels(1);
      texture->setSampleCount(PhGpuSampleCount::Count1);
      if (!texture->create())
        return;
      copy.texture = std::move(texture);
    }
    auto cb = device->acquireCommandBuffer();
    if (!cb)
      return;
    cb->blitTexture(*frame.texture, *copy.texture, 0, 0,
                    static_cast<int>(copy.texture->width()),
                    static_cast<int>(copy.texture->height()),
                    PhColor(0.0f, 0.0f, 0.0f, 0.0f));
    cb->submit(/*waitForIdle=*/false);
    copy.texture->setContentStamp(stamp);
    copy.sourceTimeNs = stamp.timeNs;
    copy.stamp = stamp;
    ++copy.version;
  }

  Output *findOutput(uint64_t id) {
    for (auto &o : outputs)
      if (o.id == id)
        return &o;
    return nullptr;
  }

  Output *findByComponentId(const std::string &componentId) {
    if (componentId.empty())
      return nullptr;
    for (auto &o : outputs)
      if (o.componentId == componentId)
        return &o;
    return nullptr;
  }

  // The outputs declared at the last sync, so present() notices one being
  // added or a scene opening without rebuilding anything each frame.
  std::string sceneSignature;
  // What present() last told the scene board about outputs and displays.
  std::map<std::string, std::shared_ptr<PhDisplayClock>> publishedOutputScenes;

  // Only used when no playback device is open and the frame loop has to pace
  // the mixer itself.
  // The audio server's bus layout the taps were last sized against.
  uint64_t mixLayoutVersion = 0;

  // Drop targets no output references anymore, but for those `kept`.
  void pruneTargets(const std::unordered_set<std::string> &kept = {});
  // Without dropping its target. False when there is none of this id.
  bool eraseOutput(uint64_t id);
};

PhOutputServer::PhOutputServer() : _impl(std::make_unique<Impl>()) {}
PhOutputServer::~PhOutputServer() { finalize(); }

bool PhOutputServer::initialize() {
  if (_impl->presentationThread.joinable())
    return true;
  _impl->presentationThread = std::jthread([this](std::stop_token stop) {
    PhThread::setCurrentThreadName("Output presentation");
    // It presents the windows on the projectors: it must wake on time to pick
    // each frame up.
    PhThread::setCurrentThreadPriority(PhThread::Priority::High);
    // A frame a target could not take is offered again a moment later; the
    // longest wait is only a net under a frame published without telling.
    constexpr auto kRetry = std::chrono::milliseconds(1);
    constexpr auto kIdle = std::chrono::milliseconds(100);
    while (!stop.stop_requested()) {
      // Before presenting, so a frame published meanwhile is not slept past.
      const uint64_t seen = PhSceneBoard::frameCount();
      const bool owed = presentTargets(true);
      PhSceneBoard::waitForFrame(
          seen, std::chrono::steady_clock::now() + (owed ? kRetry : kIdle),
          stop);
    }
  });
  return true;
}

void PhOutputServer::finalize() {
  if (_impl->presentationThread.joinable()) {
    _impl->presentationThread.request_stop();
    _impl->presentationThread.join();
  }
  clear();
}

size_t PhOutputServer::outputCount() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->outputs.size();
}

std::vector<PhOutputInfo> PhOutputServer::outputs() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<PhOutputInfo> infos;
  infos.reserve(_impl->outputs.size());
  for (const auto &o : _impl->outputs) {
    std::string desc;
    for (const auto &t : _impl->targets)
      if (t.key == o.targetId && t.target)
        desc = t.target->describe();
    infos.push_back({o.id, o.sceneId, o.canvasId, o.targetId, std::move(desc)});
  }
  return infos;
}

namespace {
// Give a target its sound, if it takes any. The tap listens to the bus the
// device names (empty = the master mix, i.e. what the speakers get) and is as
// wide as that bus is; the mixer writes it once per block and the target
// drains it on its own clock.
//
// The bus is named, not held. Which bus the name means is the audio server's
// to resolve, and it does so again whenever the project's buses change -- so
// a stream opened before its bus was declared carries it from the moment it
// is.
void attachAudio(TargetEntry &entry, const std::string &audioBus) {
  if (!entry.target || !entry.target->caps().acceptsAudio)
    return;
  auto &audio = PhEngine::instance().getSubsystem<PhAudioServer>();
  entry.tap = std::make_unique<PhAudioTap>(audio.sampleRate(),
                                           audio.busChannels(audioBus));
  entry.tapBus = audioBus;
  audio.addTap(entry.tap.get(), audioBus);
  entry.target->setAudioTap(entry.tap.get());
}

// Take a target's tap back off the mix before the tap dies.
void detachAudio(TargetEntry &entry) {
  if (!entry.tap)
    return;
  PhEngine::instance().getSubsystem<PhAudioServer>().removeTap(entry.tap.get());
  if (entry.target)
    entry.target->setAudioTap(nullptr);
  entry.tap.reset();
}
} // namespace

void PhOutputServer::Impl::pruneTargets(
    const std::unordered_set<std::string> &kept) {
  std::erase_if(targets, [&](TargetEntry &t) {
    const bool used =
        kept.contains(t.key) ||
        std::any_of(outputs.begin(), outputs.end(),
                    [&](const Output &o) { return o.targetId == t.key; });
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
                                   std::shared_ptr<PhOutputResource> target,
                                   const PhOutputLayout &layout) {
  std::lock_guard lock(_impl->mutex);
  if (sceneId.empty() || canvasId.empty() || !target)
    return 0;
  auto runtime = runtimeFor(sceneId);
  if (!runtime)
    return 0;

  // The asset is the identity: two outputs pointing at one device share its
  // target, which is what a video wall and a two-layer stream both are.
  const std::string key = target->id();
  const PhOutputBinding binding = bindingFor(key);
  bool haveTarget =
      std::any_of(_impl->targets.begin(), _impl->targets.end(),
                  [&](const TargetEntry &t) { return t.key == key; });
  if (!haveTarget) {
    // Two devices cannot share a screen: a swapchain is acquired once per
    // window per frame, so the second window would never present. Saying so is
    // better than opening one that stays black.
    // Asked of the device, not read from a stored number: which screen a name
    // means is only true for as long as the cables are what they are.
    const uint32_t display = target->occupiedDisplay();
    if (target->occupiesDisplay() &&
        std::any_of(_impl->targets.begin(), _impl->targets.end(),
                    [&](const TargetEntry &t) {
                      return t.occupiesDisplay && t.display == display;
                    })) {
      PH_LOG_WARN("PhOutputServer: '{}' wants display {}, which another output "
                  "already occupies -- one screen shows one output",
                  target->name(), display);
      return 0;
    }

    auto created = target->createTarget(binding);
    if (!created)
      return 0;
    created->setOutputColor(target->outputColor());
    created->setHdrMetadata(target->hdrMetadata());
    if (!created->open())
      return 0;
    TargetEntry entry;
    entry.key = key;
    entry.target = std::move(created);
    entry.display = display;
    entry.occupiesDisplay = target->occupiesDisplay();
    attachAudio(entry, target->audioBus());
    _impl->targets.push_back(std::move(entry));
  }

  Output output;
  output.id = _impl->nextId++;
  output.sceneId = sceneId;
  output.canvasId = canvasId;
  output.viewportId = kOutputViewportTag | output.id;
  output.targetId = key;
  output.builtVersion = target->version();
  output.builtBinding = binding;
  output.layout = layout;
  addCanvasRenderRequest(*runtime, output.viewportId, canvasId);
  _impl->outputs.push_back(std::move(output));
  return _impl->outputs.back().id;
}

void PhOutputServer::setOutputLayout(uint64_t outputId,
                                     const PhOutputLayout &layout) {
  std::lock_guard lock(_impl->mutex);
  if (auto *o = _impl->findOutput(outputId))
    o->layout = layout;
}

void PhOutputServer::setOutputCrop(uint64_t outputId, float x, float y, float w,
                                   float h) {
  std::lock_guard lock(_impl->mutex);
  if (auto *o = _impl->findOutput(outputId)) {
    o->layout.cropX = x;
    o->layout.cropY = y;
    o->layout.cropW = w;
    o->layout.cropH = h;
  }
}

void PhOutputServer::setOutputDstRect(uint64_t outputId, float x, float y,
                                      float w, float h) {
  std::lock_guard lock(_impl->mutex);
  if (auto *o = _impl->findOutput(outputId)) {
    o->layout.dstX = x;
    o->layout.dstY = y;
    o->layout.dstW = w;
    o->layout.dstH = h;
  }
}

void PhOutputServer::setOutputBlend(uint64_t outputId,
                                    const PhEdgeBlend &blend) {
  std::lock_guard lock(_impl->mutex);
  if (auto *o = _impl->findOutput(outputId))
    o->layout.blend = blend;
}

PhOutputLayout PhOutputServer::getOutputLayout(uint64_t outputId) const {
  std::lock_guard lock(_impl->mutex);
  if (auto *o = _impl->findOutput(outputId))
    return o->layout;
  return {};
}

bool PhOutputServer::Impl::eraseOutput(uint64_t id) {
  const auto it = std::ranges::find(outputs, id, &Output::id);
  if (it == outputs.end())
    return false;
  if (auto runtime = runtimeFor(it->sceneId))
    runtime->removeRenderRequest(it->viewportId);
  outputs.erase(it);
  return true;
}

void PhOutputServer::removeOutput(uint64_t outputId) {
  std::lock_guard lock(_impl->mutex);
  if (_impl->eraseOutput(outputId))
    _impl->pruneTargets();
}

void PhOutputServer::removeOutputsOfTargetType(const std::string &typeName) {
  std::lock_guard lock(_impl->mutex);
  std::vector<uint64_t> doomed;
  for (const auto &o : _impl->outputs) {
    auto resource = resourceFor(o.targetId);
    if (!resource)
      continue;
    auto *type = resource->typeInfo();
    if (type && type->name() == typeName)
      doomed.push_back(o.id);
  }
  for (uint64_t id : doomed)
    removeOutput(id);
}

void PhOutputServer::clear() {
  std::lock_guard lock(_impl->mutex);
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
  _impl->canvasCopies.clear();
  // After the targets, before the device: the compositor's pipelines outlive
  // any one target but not the GPU.
  // ⚠️ Under the GPU render lock: the output worker may be presenting a
  // selfSynchronized target right now, without the server lock, and every use
  // of the compositor is under that lock (see presentTargets). Freed without
  // it, the pipelines went out from under a render in progress.
  {
    std::lock_guard gpuLock(PhGpuServer::renderMutex());
    _impl->compositor.invalidate();
  }
  // No display is gone out on any more; the clocks' watchers stop with them.
  if (!_impl->publishedOutputScenes.empty()) {
    _impl->publishedOutputScenes.clear();
    PhSceneBoard::setOutputScenes({});
  }
}

void PhOutputServer::syncOutputs() {
  std::lock_guard lock(_impl->mutex);
  auto *bindings = PhSettingsServer::section<PhOutputBindings>();

  // Every output of every open scene. Closing a show retires its outputs;
  // opening another one raises them. Nothing names an active show, because
  // "which venue this machine is at" is not a project decision.
  //
  // The master switch works by producing no screens at all, so turning output
  // off closes the windows rather than freezing the last frame in them --
  // otherwise "off" would still look like a running show from the audience.
  const std::vector<LayoutOutput> screens =
      (bindings && !bindings->outputEnabled) ? std::vector<LayoutOutput>{}
                                             : collectOpenScreens();

  // Retire outputs no longer declared, whose scene closed, or whose device
  // asset was edited -- a target built from properties that have since changed
  // describes a device that is no longer the one the project asks for.
  //
  // ⚠️ A device that goes on being asked for is not let go of in between: one
  // scene taking over from another (PhSceneDirector) would close the window on
  // the projector and open it again, and the audience would see the desktop.
  // It holds the last picture until the new output has one.
  std::unordered_set<std::string> kept;
  for (const auto &screen : screens)
    kept.insert(screen.targetId);
  std::vector<uint64_t> stale;
  for (const auto &o : _impl->outputs) {
    if (o.componentId.empty())
      continue; // created imperatively; not ours to reconcile
    const auto declared = std::find_if(
        screens.begin(), screens.end(), [&](const LayoutOutput &s) {
          return s.componentId == o.componentId && s.sceneId == o.sceneId;
        });
    if (declared == screens.end() || declared->targetId != o.targetId ||
        declared->canvasId != o.canvasId) {
      stale.push_back(o.id);
      continue;
    }
    if (auto *output = _impl->findOutput(o.id))
      output->layout.signal = declared->signal;
    auto resource = resourceFor(o.targetId);
    if (!resource || resource->version() != o.builtVersion ||
        bindingFor(o.targetId) != o.builtBinding) {
      stale.push_back(o.id);
      kept.erase(o.targetId);
    }
  }
  for (uint64_t id : stale)
    _impl->eraseOutput(id);
  // Before any is opened: another device may be on the same screen.
  _impl->pruneTargets(kept);

  // The whole canvas goes to the whole of the target, fitted to it: placement
  // on a wall is a mapping canvas's job, not this one's.
  for (const auto &screen : screens) {
    if (_impl->findByComponentId(screen.componentId))
      continue;
    // A device whose asset is gone is not an error to report every frame: the
    // scene still points at it, so restoring the asset restores the output.
    auto resource = resourceFor(screen.targetId);
    if (!resource)
      continue;

    PhOutputLayout layout;
    layout.signal = screen.signal;
    const uint64_t id =
        addOutput(screen.sceneId, screen.canvasId, std::move(resource), layout);
    if (auto *added = _impl->findOutput(id))
      added->componentId = screen.componentId;
  }
  // And what was kept for an output that could not be added after all.
  _impl->pruneTargets();
}

// A tap is sized from its bus when it is attached, and a stream tells its
// receivers how many channels it carries when it opens. So when a bus changes
// width -- or the name starts meaning a different bus -- the tap is made again
// rather than left carrying the first two channels of something wider.
void PhOutputServer::resizeAudioTaps() {
  auto &audio = PhEngine::instance().getSubsystem<PhAudioServer>();
  if (audio.mixLayoutVersion() == _impl->mixLayoutVersion)
    return;
  _impl->mixLayoutVersion = audio.mixLayoutVersion();
  for (TargetEntry &entry : _impl->targets) {
    if (!entry.tap || entry.tap->channels() == audio.busChannels(entry.tapBus))
      continue;
    const std::string bus = entry.tapBus;
    detachAudio(entry);
    attachAudio(entry, bus);
  }
}

void PhOutputServer::present() {
  // Devices show frames as they come, at a rate of their own: nothing for a
  // show that is driven frame by frame.
  if (PhShowClock::isDriven())
    return;
  std::lock_guard lock(_impl->mutex);
  // Scenes open and close, and outputs are added to and removed from them,
  // while outputs wait to be bound. Noticing both is what makes an output go
  // live the moment it is added and survive its scene closing and reopening.
  // Only the published directories are read; nothing is rebuilt per frame.
  {
    std::string signature;
    for (const auto &screen : collectOpenScreens()) {
      signature += screen.sceneId + '/' + screen.componentId + '|' +
                   screen.canvasId + '#' + screen.targetId;
      // The device's version too: editing an asset's properties has to rebuild
      // the target, and nothing else here would notice that it had changed.
      if (auto resource = resourceFor(screen.targetId))
        signature += '@' + std::to_string(resource->version());
      signature += ';';
    }
    if (signature != _impl->sceneSignature) {
      _impl->sceneSignature = std::move(signature);
      syncOutputs();
    }
  }

  // Which scenes go out, and on which display, for the scenes drawing for them
  // to time their steps by (PhSceneBoard::displayClockOf) and to spare the
  // outputs their previews' cost. Posted only when it changes.
  {
    std::map<std::string, std::shared_ptr<PhDisplayClock>> scenes;
    for (const auto &o : _impl->outputs) {
      auto &clock = scenes[o.sceneId];
      for (const auto &t : _impl->targets)
        if (t.key == o.targetId && t.target && !clock)
          clock = t.target->displayClock();
    }
    if (scenes != _impl->publishedOutputScenes) {
      _impl->publishedOutputScenes = scenes;
      PhSceneBoard::setOutputScenes(std::move(scenes));
    }
  }

  resizeAudioTaps();

  presentTargets(false);
}

std::optional<PhOutputPointerHit>
PhOutputServer::locateWindowPoint(uint32_t windowId, float x, float y) const {
  SDL_Window *window = windowId ? SDL_GetWindowFromID(windowId) : nullptr;
  int width = 0, height = 0;
  if (!window || !SDL_GetWindowSize(window, &width, &height) || width <= 0 ||
      height <= 0)
    return std::nullopt;
  std::lock_guard lock(_impl->mutex);
  for (const auto &entry : _impl->targets) {
    if (!entry.target || entry.target->windowId() != windowId)
      continue;
    // Drawn in order, so the last one under the point is the one seen.
    for (auto it = entry.placed.rbegin(); it != entry.placed.rend(); ++it) {
      // Proportions are the same in logical and in drawable pixels, so the
      // composite's own placement answers in the window's units.
      const auto placed = PhOutputCompositor::placement(
          it->layer, it->sourceWidth, it->sourceHeight,
          static_cast<float>(width), static_cast<float>(height));
      if (!placed || x < placed->x || y < placed->y ||
          x >= placed->x + placed->w || y >= placed->y + placed->h)
        continue;
      const PhOutputFeed &l = it->layer;
      const float cropX = l.srcW > 0.0f ? l.srcX : 0.0f;
      const float cropY = l.srcH > 0.0f ? l.srcY : 0.0f;
      const float cropW = l.srcW > 0.0f ? l.srcW : 1.0f;
      const float cropH = l.srcH > 0.0f ? l.srcH : 1.0f;
      PhOutputPointerHit hit;
      hit.sceneId = it->sceneId;
      hit.canvasId = it->canvasId;
      hit.x = (cropX + (x - placed->x) / placed->w * cropW) * it->sourceWidth;
      hit.y = (cropY + (y - placed->y) / placed->h * cropH) * it->sourceHeight;
      return hit;
    }
    return std::nullopt;
  }
  return std::nullopt;
}

std::optional<PhVector2f>
PhOutputServer::locateCanvasPoint(uint32_t windowId, const std::string &sceneId,
                                  const std::string &canvasId, float x,
                                  float y) const {
  SDL_Window *window = windowId ? SDL_GetWindowFromID(windowId) : nullptr;
  int width = 0, height = 0;
  if (!window || !SDL_GetWindowSize(window, &width, &height))
    return std::nullopt;
  std::lock_guard lock(_impl->mutex);
  for (const auto &entry : _impl->targets) {
    if (!entry.target || entry.target->windowId() != windowId)
      continue;
    for (auto it = entry.placed.rbegin(); it != entry.placed.rend(); ++it) {
      if (it->sceneId != sceneId || it->canvasId != canvasId ||
          it->sourceWidth <= 0.0f || it->sourceHeight <= 0.0f)
        continue;
      const auto placed = PhOutputCompositor::placement(
          it->layer, it->sourceWidth, it->sourceHeight,
          static_cast<float>(width), static_cast<float>(height));
      if (!placed)
        continue;
      const PhOutputFeed &l = it->layer;
      const float cropX = l.srcW > 0.0f ? l.srcX : 0.0f;
      const float cropY = l.srcH > 0.0f ? l.srcY : 0.0f;
      const float cropW = l.srcW > 0.0f ? l.srcW : 1.0f;
      const float cropH = l.srcH > 0.0f ? l.srcH : 1.0f;
      return PhVector2f(
          placed->x + (x / it->sourceWidth - cropX) / cropW * placed->w,
          placed->y + (y / it->sourceHeight - cropY) / cropH * placed->h);
    }
  }
  return std::nullopt;
}

bool PhOutputServer::presentTargets(bool workerThread) {
  // Presents a selfSynchronized target owes, run once the server lock is let
  // go: the main thread takes that lock for everything it does with outputs,
  // and must never be left waiting on a present in progress (see
  // PhOutputTargetCaps::selfSynchronized).
  // The frame each output was marked as having shown, and what it had shown
  // before: a present that delivers nothing puts the old mark back.
  struct Advance {
    uint64_t outputId = 0;
    uint64_t previous = 0;
    uint64_t marked = 0;
    PhFrameStamp stamp;
    int64_t frameNs = 0; // StatsAccumulator::shownFrame
  };
  struct PendingPresent {
    std::shared_ptr<PhOutputTarget> target;
    std::shared_ptr<PhDisplayClock> clock;
    std::vector<PhOutputFeed> layers;
    std::vector<std::shared_ptr<const PhSceneRenderGpuFrame>> frameOwners;
    std::vector<Advance> advances;
  };
  std::vector<PendingPresent> unlocked;

  // After a present: count what was handed over, or -- for a frame the target
  // could not take (no swapchain image free) -- put the mark back so the next
  // poll offers it again rather than wait for a newer one, which at the scene
  // rate is a whole frame away: a visible stutter. Under the server lock.
  // A frame delivered to a display also tells that display's clock where in
  // the refresh frames are arriving, which is what the scenes drawing for it
  // time their steps by (PhDisplayClock::presented).
  bool owed = false;
  const auto settle = [this, &owed](const std::vector<Advance> &advances,
                                    bool delivered, PhDisplayClock *clock) {
    const int64_t now = PhHostClock::now();
    if (delivered && clock && !advances.empty())
      clock->presented(now);
    if (delivered && !advances.empty())
      PhSceneBoard::presented();
    for (const auto &advance : advances) {
      auto *o = _impl->findOutput(advance.outputId);
      if (!o)
        continue;
      if (delivered) {
        o->stats.shownFrame(advance.stamp, now, advance.frameNs);
        if (clock)
          o->stats.onRefresh(*clock, now);
      } else if (o->lastFrameIndex == advance.marked) {
        o->lastFrameIndex = advance.previous;
        ++o->stats.retried;
        owed = true;
      }
    }
  };

  std::unique_lock lock(_impl->mutex);
  ++_impl->presentPass;

  std::vector<uint64_t> toRemove;

  for (auto &entry : _impl->targets) {
    if (!entry.target)
      continue;
    if (entry.target->closeRequested()) {
      if (!workerThread)
        for (auto &o : _impl->outputs)
          if (o.targetId == entry.key)
            toRemove.push_back(o.id);
      continue;
    }
    const bool targetUsesWorker = !entry.target->caps().requiresMainThread;
    if (targetUsesWorker != workerThread)
      continue;

    // Gather this target's layers, and present only when one of them changed --
    // a still canvas costs nothing.
    std::vector<PhOutputFeed> layers;
    // Keep each published frame alive until present() has finished using the
    // raw texture pointer stored in its layer.
    std::vector<std::shared_ptr<const PhSceneRenderGpuFrame>> frameOwners;
    std::vector<Advance> advances;
    bool changed = false;
    // Frames reach this target as fast as its fastest source publishes them,
    // which is the rate it should be declaring downstream.
    PhFrameRatio frameRate{0, 1};
    entry.placed.clear();
    for (auto &o : _impl->outputs) {
      if (o.targetId != entry.key)
        continue;
      auto runtime = runtimeFor(o.sceneId);
      if (!runtime)
        continue;
      // Compared by cross-multiplication: two ratios are ordered without
      // turning either into the floating-point number it is not.
      const PhFrameRatio candidate = runtime->targetFrameRatio();
      if (candidate.denominator > 0 &&
          static_cast<int64_t>(candidate.numerator) * frameRate.denominator >
              static_cast<int64_t>(frameRate.numerator) * candidate.denominator)
        frameRate = candidate;
      auto frame = runtime->latestGpuFrame(o.viewportId);
      if (!frame || !frame->isValid())
        continue;
      frame = _impl->agreedFrame(o, std::move(frame));
      frameOwners.push_back(frame);
      if (frame->frameIndex != o.lastFrameIndex) {
        changed = true;
        advances.push_back({o.id, o.lastFrameIndex, frame->frameIndex,
                            frame->stamp,
                            playingFrameNs(*runtime, candidate, frame->stamp)});
        o.lastFrameIndex = frame->frameIndex;
      }
      PhOutputFeed layer;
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
      layer.signal = o.layout.signal;
      layers.push_back(layer);
      TargetEntry::Placed placed;
      placed.layer = layer;
      placed.layer.texture = nullptr;
      placed.sourceWidth = static_cast<float>(frame->texture->width());
      placed.sourceHeight = static_cast<float>(frame->texture->height());
      placed.sceneId = o.sceneId;
      placed.canvasId = o.canvasId;
      entry.placed.push_back(std::move(placed));
    }
    if (frameRate.numerator > 0 &&
        (frameRate.numerator != entry.frameRate.numerator ||
         frameRate.denominator != entry.frameRate.denominator)) {
      entry.frameRate = frameRate;
      entry.target->setFrameRate(frameRate);
    }
    if (auto resource = resourceFor(entry.key)) {
      auto timecode = resource->timecodeSource();
      if (timecode != entry.timecode) {
        entry.timecode = timecode;
        entry.target->setTimecodeSource(std::move(timecode));
      }
    }
    if (changed && !layers.empty()) {
      auto clock = entry.target->displayClock();
      if (!workerThread) {
        entry.target->present(_impl->compositor, layers);
        settle(advances, entry.target->lastPresentDelivered(), clock.get());
      } else if (entry.target->caps().selfSynchronized) {
        unlocked.push_back({entry.target, std::move(clock), std::move(layers),
                            std::move(frameOwners), std::move(advances)});
      } else {
        std::lock_guard gpuLock(PhGpuServer::renderMutex());
        entry.target->present(_impl->compositor, layers);
        settle(advances, entry.target->lastPresentDelivered(), clock.get());
      }
    }
  }

  if (!workerThread)
    for (uint64_t id : toRemove)
      removeOutput(id);

  lock.unlock();
  // The compositor is shared, but every use of it is under the GPU render lock,
  // which these targets take themselves.
  for (auto &pending : unlocked) {
    pending.target->present(_impl->compositor, pending.layers);
    const bool delivered = pending.target->lastPresentDelivered();
    std::lock_guard relock(_impl->mutex);
    settle(pending.advances, delivered, pending.clock.get());
  }
  return owed;
}

std::vector<PhOutputStats> PhOutputServer::outputStats() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<PhOutputStats> out;
  out.reserve(_impl->outputs.size());
  for (const auto &o : _impl->outputs) {
    const StatsAccumulator &s = o.stats;
    PhOutputStats stats;
    stats.outputId = o.id;
    stats.sceneId = o.sceneId;
    stats.canvasId = o.canvasId;
    stats.originSceneId = s.originSceneId;
    stats.framesShown = s.shown;
    if (s.shown > 0) {
      stats.latencyAvgMs = s.latencySum / static_cast<double>(s.shown);
      stats.handoverAvgMs = s.handoverSum / static_cast<double>(s.shown);
    }
    stats.latencyMaxMs = s.latencyMax;
    stats.repeatedFrames = s.repeated;
    stats.skippedFrames = s.skipped;
    stats.droppedFrames = s.dropped;
    if (s.intervals > 0) {
      const double n = static_cast<double>(s.intervals);
      stats.intervalAvgMs = s.intervalSum / n;
      stats.intervalJitterMs = std::sqrt(
          std::max(0.0, s.intervalSquares / n -
                            stats.intervalAvgMs * stats.intervalAvgMs));
    }
    stats.intervalMaxMs = s.intervalMax;
    stats.retriedPresents = s.retried;
    stats.refreshHz = s.refreshHz;
    stats.refreshesRepeated = s.refreshesRepeated;
    stats.framesNeverShown = s.neverShown;
    if (s.onDisplay > 0)
      stats.refreshMarginAvgMs = s.marginSum / static_cast<double>(s.onDisplay);
    stats.refreshMarginMinMs = s.marginMin;
    out.push_back(std::move(stats));
  }
  return out;
}

void PhOutputServer::resetOutputStats() {
  std::lock_guard lock(_impl->mutex);
  for (auto &o : _impl->outputs)
    o.stats = {};
}

PH_REGISTRATION {
  PhType<PhOutputStats>("OutputStats")
      .module("Output")
      .constructor<>()
      .property("outputId", &PhOutputStats::outputId)
      .property("sceneId", &PhOutputStats::sceneId)
      .property("canvasId", &PhOutputStats::canvasId)
      .property("originSceneId", &PhOutputStats::originSceneId)
      .property("framesShown", &PhOutputStats::framesShown)
      .property("latencyAvgMs", &PhOutputStats::latencyAvgMs)
      .property("latencyMaxMs", &PhOutputStats::latencyMaxMs)
      .property("handoverAvgMs", &PhOutputStats::handoverAvgMs)
      .property("repeatedFrames", &PhOutputStats::repeatedFrames)
      .property("skippedFrames", &PhOutputStats::skippedFrames)
      .property("droppedFrames", &PhOutputStats::droppedFrames)
      .property("intervalAvgMs", &PhOutputStats::intervalAvgMs)
      .property("intervalJitterMs", &PhOutputStats::intervalJitterMs)
      .property("intervalMaxMs", &PhOutputStats::intervalMaxMs)
      .property("retriedPresents", &PhOutputStats::retriedPresents)
      .property("refreshHz", &PhOutputStats::refreshHz)
      .property("refreshesRepeated", &PhOutputStats::refreshesRepeated)
      .property("framesNeverShown", &PhOutputStats::framesNeverShown)
      .property("refreshMarginAvgMs", &PhOutputStats::refreshMarginAvgMs)
      .property("refreshMarginMinMs", &PhOutputStats::refreshMarginMinMs);

  PhType<PhOutputServer>("OutputServer")
      .module("Output")
      .base<PhSubsystem>()
      .method("outputStats", &PhOutputServer::outputStats)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Per output, since the last reset: delay from the frame it began "
            "as (a 3D camera's, or the canvas's own) to being handed to the "
            "device, frames shown twice or never, and the spacing of what was "
            "delivered. Handed over, not lit: the display's own refresh wait "
            "and scan-out come on top.")
      .method("resetOutputStats", &PhOutputServer::resetOutputStats)
      .method("outputCount", &PhOutputServer::outputCount)
      .method("removeOutput", &PhOutputServer::removeOutput)
      .params({"outputId"})
      .method("clear", &PhOutputServer::clear)
      .method("present", &PhOutputServer::present)
      .meta(PhMeta::Internal);
}
