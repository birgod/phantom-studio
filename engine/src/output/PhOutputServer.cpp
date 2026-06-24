#include "PhOutputServer.hpp"
#include "PhEngine.hpp"
#include "PhImage.hpp"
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

struct Output {
  uint64_t id = 0;
  std::string sceneId;
  std::string canvasId;
  uint64_t viewportId = 0;
  std::unique_ptr<PhVideoSink> sink;
  uint64_t lastFrameIndex = std::numeric_limits<uint64_t>::max();
  PhImage scratch;
};
} // namespace

struct PhOutputServer::Impl {
  std::vector<Output> outputs;
  uint64_t nextId = 1;
};

PhOutputServer::PhOutputServer() : _impl(std::make_unique<Impl>()) {}
PhOutputServer::~PhOutputServer() { clear(); }

bool PhOutputServer::initialize() { return true; }
void PhOutputServer::finalize() { clear(); }

size_t PhOutputServer::outputCount() const { return _impl->outputs.size(); }

std::vector<PhOutputInfo> PhOutputServer::getOutputs() const {
  std::vector<PhOutputInfo> infos;
  infos.reserve(_impl->outputs.size());
  for (const auto &o : _impl->outputs)
    infos.push_back({o.id, o.sceneId, o.canvasId,
                     o.sink ? o.sink->describe() : std::string{}});
  return infos;
}

static std::shared_ptr<PhSceneRuntime> runtimeFor(const std::string &sceneId) {
  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  return ss ? ss->getRuntimeForSceneId(sceneId) : nullptr;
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
  output.sink = std::move(sink);

  // Register a canvas-output render request so the runtime produces this
  // canvas's master-texture frame (size comes from the canvas).
  PhSceneRenderRequest request;
  request.viewportId = output.viewportId;
  request.width = 1;
  request.height = 1;
  request.editorView = false;
  request.enabled = true;
  request.canvasId = canvasId;
  runtime->setRenderRequest(std::move(request));

  _impl->outputs.push_back(std::move(output));
  return _impl->outputs.back().id;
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
}

void PhOutputServer::clear() {
  for (auto &output : _impl->outputs) {
    if (auto runtime = runtimeFor(output.sceneId))
      runtime->removeRenderRequest(output.viewportId);
    if (output.sink)
      output.sink->close();
  }
  _impl->outputs.clear();
}

void PhOutputServer::present() {
  std::vector<uint64_t> toRemove;

  for (auto &output : _impl->outputs) {
    if (output.sink->closeRequested()) {
      toRemove.push_back(output.id);
      continue;
    }
    auto runtime = runtimeFor(output.sceneId);
    if (!runtime)
      continue;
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

  for (uint64_t id : toRemove)
    removeOutput(id);
}
