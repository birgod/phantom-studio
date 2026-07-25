#include "PhOutputServer.hpp"
#include "PhCompositeWindow.hpp"
#include "PhEngine.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"
#include "PhVideoSink.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

namespace {
// Output viewport ids live in a tagged high range so they never collide with
// the editor's viewport render requests on the same runtime.
constexpr uint64_t kOutputViewportTag = 0xACE0ull << 48;

// One canvas output. Window outputs (sink == null) are layers composited into a
// per-display PhCompositeWindow; other sinks present a full frame individually.
struct Output {
  uint64_t id = 0;
  std::string sceneId;
  std::string canvasId;
  uint64_t viewportId = 0;
  uint64_t lastFrameIndex = std::numeric_limits<uint64_t>::max();

  // Composite-window layer (sink == null).
  uint32_t windowKey =
      0; // target display id; outputs sharing it share a window
  float srcX = 0.0f, srcY = 0.0f, srcW = 1.0f, srcH = 1.0f; // crop
  float dstX = 0.0f, dstY = 0.0f, dstW = 1.0f, dstH = 1.0f; // placement
  PhEdgeBlend blend;                                        // soft-edge blend

  // Generic sink (NDI/DeckLink, future); when set this is not a window layer.
  std::unique_ptr<PhVideoSink> sink;
  bool gpu = false;
  PhImage scratch;

  bool isWindowLayer() const { return sink == nullptr; }
};

struct CompositeWindowEntry {
  uint32_t key = 0;
  std::unique_ptr<PhCompositeWindow> window;
};
} // namespace

struct SinkType {
  PhVideoSinkTypeInfo info;
  PhVideoSinkFactory factory;
};

struct PhOutputServer::Impl {
  std::vector<Output> outputs;
  std::vector<CompositeWindowEntry> windows; // per-display composite windows
  std::vector<SinkType> sinkTypes;
  uint64_t nextId = 1;
};

PhOutputServer::PhOutputServer() : _impl(std::make_unique<Impl>()) {}
PhOutputServer::~PhOutputServer() { clear(); }

bool PhOutputServer::initialize() { return true; }

void PhOutputServer::finalize() { clear(); }

void PhOutputServer::registerSinkType(const PhVideoSinkTypeInfo &info,
                                      PhVideoSinkFactory factory) {
  if (info.type.empty() || !factory)
    return;
  // Replace an existing registration of the same type.
  std::erase_if(_impl->sinkTypes,
                [&](const SinkType &s) { return s.info.type == info.type; });
  _impl->sinkTypes.push_back({info, std::move(factory)});
}

std::vector<PhVideoSinkTypeInfo> PhOutputServer::getSinkTypes() const {
  // Built-in composite "window" output, then plugin-registered sinks.
  std::vector<PhVideoSinkTypeInfo> infos;
  infos.push_back({"window", "SDL Window", true});
  for (const auto &s : _impl->sinkTypes)
    infos.push_back(s.info);
  return infos;
}

size_t PhOutputServer::outputCount() const { return _impl->outputs.size(); }

std::vector<PhOutputInfo> PhOutputServer::getOutputs() const {
  std::vector<PhOutputInfo> infos;
  infos.reserve(_impl->outputs.size());
  for (const auto &o : _impl->outputs) {
    std::string desc;
    if (o.sink)
      desc = o.sink->describe();
    else
      desc = o.windowKey != 0
                 ? "Window (display " + std::to_string(o.windowKey) + ")"
                 : "Window";
    infos.push_back({o.id, o.sceneId, o.canvasId, std::move(desc)});
  }
  return infos;
}

static std::shared_ptr<PhSceneRuntime> runtimeFor(const std::string &sceneId) {
  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  return ss ? ss->getRuntimeForSceneId(sceneId) : nullptr;
}

// Register the canvas-output render request so the runtime produces this
// canvas's master-texture frame (size comes from the canvas).
static void addCanvasRenderRequest(PhSceneRuntime &runtime, uint64_t viewportId,
                                   const std::string &canvasId, bool gpuFrame) {
  PhSceneRenderRequest request;
  request.viewportId = viewportId;
  request.width = 1;
  request.height = 1;
  request.editorView = false;
  request.enabled = true;
  request.canvasId = canvasId;
  request.gpuFrame = gpuFrame;
  runtime.setRenderRequest(std::move(request));
}

uint64_t PhOutputServer::addOutput(const std::string &sceneId,
                                   const std::string &canvasId,
                                   std::unique_ptr<PhVideoSink> sink) {
  if (!sink || sceneId.empty() || canvasId.empty())
    return 0;
  auto runtime = runtimeFor(sceneId);
  if (!runtime)
    return 0;
  if (!sink->open())
    return 0;

  Output output;
  output.id = _impl->nextId++;
  output.sceneId = sceneId;
  output.canvasId = canvasId;
  output.viewportId = kOutputViewportTag | output.id;
  output.gpu = sink->caps().acceptsGpuTexture;
  output.sink = std::move(sink);
  addCanvasRenderRequest(*runtime, output.viewportId, canvasId, output.gpu);
  _impl->outputs.push_back(std::move(output));
  return _impl->outputs.back().id;
}

// Find or create the composite window for a display key, applying the layer
// params (size/fullscreen come from the first layer on that display).
PhCompositeWindow *PhOutputServer::ensureWindow(const PhVideoSinkParams &params,
                                                uint32_t key) {
  for (auto &w : _impl->windows)
    if (w.key == key)
      return w.window.get();

  auto window = std::make_unique<PhCompositeWindow>(params.width, params.height,
                                                    params.title);
  window->setTargetDisplay(params.display);
  window->setFullscreen(params.fullscreen);
  if (!window->open())
    return nullptr;
  _impl->windows.push_back({key, std::move(window)});
  return _impl->windows.back().window.get();
}

uint64_t PhOutputServer::addOutput(const std::string &sceneId,
                                   const std::string &canvasId,
                                   const std::string &sinkType,
                                   const PhVideoSinkParams &params) {
  // Plugin sinks (NDI/DeckLink, future) present individually.
  for (const auto &s : _impl->sinkTypes)
    if (s.info.type == sinkType)
      return addOutput(sceneId, canvasId, s.factory(params));

  if (sinkType != "window")
    return 0;

  // Composite window output: a canvas layer in the per-display window.
  if (sceneId.empty() || canvasId.empty())
    return 0;
  auto runtime = runtimeFor(sceneId);
  if (!runtime)
    return 0;
  if (!ensureWindow(params, params.display))
    return 0;

  Output output;
  output.id = _impl->nextId++;
  output.sceneId = sceneId;
  output.canvasId = canvasId;
  output.viewportId = kOutputViewportTag | output.id;
  output.windowKey = params.display;
  output.srcX = params.cropX;
  output.srcY = params.cropY;
  output.srcW = params.cropW;
  output.srcH = params.cropH;
  output.dstX = params.dstX;
  output.dstY = params.dstY;
  output.dstW = params.dstW;
  output.dstH = params.dstH;
  output.blend = params.blend;
  addCanvasRenderRequest(*runtime, output.viewportId, canvasId, /*gpu=*/true);
  _impl->outputs.push_back(std::move(output));
  return _impl->outputs.back().id;
}

void PhOutputServer::setOutputCrop(uint64_t outputId, float x, float y, float w,
                                   float h) {
  for (auto &o : _impl->outputs)
    if (o.id == outputId) {
      if (o.sink) {
        o.sink->setCrop(x, y, w, h);
      } else {
        o.srcX = x;
        o.srcY = y;
        o.srcW = w;
        o.srcH = h;
      }
      return;
    }
}

void PhOutputServer::setOutputDstRect(uint64_t outputId, float x, float y,
                                      float w, float h) {
  for (auto &o : _impl->outputs)
    if (o.id == outputId && o.isWindowLayer()) {
      o.dstX = x;
      o.dstY = y;
      o.dstW = w;
      o.dstH = h;
      return;
    }
}

void PhOutputServer::setOutputBlend(uint64_t outputId,
                                    const PhEdgeBlend &blend) {
  for (auto &o : _impl->outputs)
    if (o.id == outputId && o.isWindowLayer()) {
      o.blend = blend;
      return;
    }
}

// Destroy a composite window once no output references it.
void PhOutputServer::pruneWindows() {
  std::erase_if(_impl->windows, [&](const CompositeWindowEntry &w) {
    const bool used = std::any_of(
        _impl->outputs.begin(), _impl->outputs.end(), [&](const Output &o) {
          return o.isWindowLayer() && o.windowKey == w.key;
        });
    if (!used && w.window)
      w.window->close();
    return !used;
  });
}

void PhOutputServer::removeOutput(uint64_t outputId) {
  auto it = std::find_if(_impl->outputs.begin(), _impl->outputs.end(),
                         [&](const Output &o) { return o.id == outputId; });
  if (it == _impl->outputs.end())
    return;
  if (auto runtime = runtimeFor(it->sceneId))
    runtime->removeRenderRequest(it->viewportId);
  if (it->sink)
    it->sink->close();
  _impl->outputs.erase(it);
  pruneWindows();
}

void PhOutputServer::clear() {
  for (auto &output : _impl->outputs) {
    if (auto runtime = runtimeFor(output.sceneId))
      runtime->removeRenderRequest(output.viewportId);
    if (output.sink)
      output.sink->close();
  }
  _impl->outputs.clear();
  for (auto &w : _impl->windows)
    if (w.window)
      w.window->close();
  _impl->windows.clear();
}

void PhOutputServer::present() {
  std::vector<uint64_t> toRemove;

  // Individual sink outputs (full-frame present each).
  for (auto &output : _impl->outputs) {
    if (!output.sink)
      continue;
    if (output.sink->closeRequested()) {
      toRemove.push_back(output.id);
      continue;
    }
    auto runtime = runtimeFor(output.sceneId);
    if (!runtime)
      continue;

    if (output.gpu) {
      auto frame = runtime->latestGpuFrame(output.viewportId);
      if (!frame || !frame->isValid() ||
          frame->frameIndex == output.lastFrameIndex)
        continue;
      output.sink->presentGpu(*frame->texture);
      output.lastFrameIndex = frame->frameIndex;
      continue;
    }

    auto frame = runtime->latestFrame(output.viewportId);
    if (!frame || !frame->isValid() ||
        frame->frameIndex == output.lastFrameIndex)
      continue;
    if (output.scratch.width() != frame->width ||
        output.scratch.height() != frame->height ||
        output.scratch.format() != PhImage::Format::RGBA8)
      output.scratch.resize(frame->width, frame->height,
                            PhImage::Format::RGBA8);
    std::memcpy(output.scratch.data(), frame->rgba.data(),
                std::min(output.scratch.totalBytes(), frame->rgba.size()));
    output.sink->presentCpu(output.scratch);
    output.lastFrameIndex = frame->frameIndex;
  }

  // Composite windows: gather every layer's latest GPU frame and present once
  // per window, but only when at least one of its layers changed this step.
  for (auto &w : _impl->windows) {
    if (!w.window)
      continue;
    if (w.window->closeRequested()) {
      for (auto &o : _impl->outputs)
        if (o.isWindowLayer() && o.windowKey == w.key)
          toRemove.push_back(o.id);
      continue;
    }

    std::vector<PhCompositeLayer> layers;
    bool changed = false;
    for (auto &o : _impl->outputs) {
      if (!o.isWindowLayer() || o.windowKey != w.key)
        continue;
      auto runtime = runtimeFor(o.sceneId);
      if (!runtime)
        continue;
      auto frame = runtime->latestGpuFrame(o.viewportId);
      if (!frame || !frame->isValid())
        continue;
      if (frame->frameIndex != o.lastFrameIndex) {
        changed = true;
        o.lastFrameIndex = frame->frameIndex;
      }
      PhCompositeLayer layer;
      layer.texture = frame->texture.get();
      layer.srcX = o.srcX;
      layer.srcY = o.srcY;
      layer.srcW = o.srcW;
      layer.srcH = o.srcH;
      layer.dstX = o.dstX;
      layer.dstY = o.dstY;
      layer.dstW = o.dstW;
      layer.dstH = o.dstH;
      layer.blend = o.blend;
      layers.push_back(layer);
    }
    if (changed && !layers.empty())
      w.window->present(layers);
  }

  for (uint64_t id : toRemove)
    removeOutput(id);
}

PH_REGISTRATION {
  PhType<PhOutputServer>("PhOutputServer")
      .module("Phantom.Output")
      .base_class<PhSubsystem>()
      .method("outputCount", &PhOutputServer::outputCount)
      .method("removeOutput", &PhOutputServer::removeOutput)
      .parameter_names({"outputId"})
      .method("clear", &PhOutputServer::clear)
      .method("present", &PhOutputServer::present);
}
