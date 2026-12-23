#include "scene/graph/nodes/drawing/PhShowDrawingNode.hpp"

#include "PhEngine.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhObjectRegistry.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphTriggerState.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhDrawing.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhDrawingLayerComponent.hpp"

#include <atomic>
#include <mutex>
#include <utility>
#include <vector>

namespace {

PhDrawingLayerComponent *layerOf(PhObject *object) {
  if (auto *drawing = dynamic_cast<PhDrawingLayerComponent *>(object))
    return drawing;
  auto *layer = dynamic_cast<PhLayer *>(object);
  return layer ? layer->getComponent<PhDrawingLayerComponent>() : nullptr;
}

// What the layer is still to be shown, handed over on its scene's thread. A
// scene that steps slower than the graph is asked once at a time, and is given
// every drawing it is to keep.
struct Mail {
  std::mutex mutex;
  bool asked = false;
  bool clear = false;
  bool keep = false;
  std::vector<std::shared_ptr<const PhDrawing>> drawings;
  std::atomic<bool> found{true};

  void deliver(PhDrawingLayerComponent *to) {
    std::lock_guard lock(mutex);
    asked = false;
    found = to != nullptr;
    if (to) {
      if (clear)
        to->clear();
      for (auto &drawing : drawings)
        to->show(std::move(drawing), keep);
    }
    clear = false;
    drawings.clear();
  }
};

} // namespace

struct PhShowDrawingNode::Impl {
  std::string targetId;
  bool keep = false;
  PhGraphTriggerState clear;
  std::shared_ptr<Mail> mail = std::make_shared<Mail>();

  void send(std::shared_ptr<const PhDrawing> drawing, bool cleared) {
    if (targetId.empty())
      return;
    bool ask = false;
    {
      std::lock_guard lock(mail->mutex);
      if (cleared) {
        mail->clear = true;
        mail->drawings.clear();
      }
      mail->keep = keep;
      if (!keep)
        mail->drawings.clear();
      if (mail->drawings.empty() || mail->drawings.back() != drawing)
        mail->drawings.push_back(std::move(drawing));
      ask = !std::exchange(mail->asked, true);
    }
    auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    if (auto runtime =
            scenes ? scenes->findRuntimeForObject(targetId) : nullptr) {
      if (ask)
        runtime->postTask([id = targetId, mail = mail](PhScene &scene) {
          mail->deliver(layerOf(scene.findObjectById(id)));
        });
      return;
    }
    // In a scene nobody runs but whoever runs this graph.
    const auto object = PhObjectRegistry::find(targetId);
    mail->deliver(layerOf(object.get()));
  }
};

PhShowDrawingNode::PhShowDrawingNode() : _impl(std::make_unique<Impl>()) {
  setName("Show Drawing");
  // ⚠️ Every frame though nothing changed: the scene may have been stopped and
  // started since. The layer knows one it has.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("drawing", "drawing");
  addExecInput("clear");
  addOutput("error", "string");
}

PhShowDrawingNode::~PhShowDrawingNode() = default;

const std::string &PhShowDrawingNode::targetId() const {
  return _impl->targetId;
}
void PhShowDrawingNode::setTargetId(const std::string &id) {
  if (_impl->targetId == id)
    return;
  // Off the one before.
  _impl->send(nullptr, true);
  _impl->targetId = id;
  _impl->mail = std::make_shared<Mail>();
  notifyPropertyChanged("targetId");
}
bool PhShowDrawingNode::keep() const { return _impl->keep; }
void PhShowDrawingNode::setKeep(bool keep) {
  if (_impl->keep == keep)
    return;
  _impl->keep = keep;
  notifyPropertyChanged("keep");
}

void PhShowDrawingNode::process() {
  _impl->send(findInput("drawing")->value().getAs<PhDrawing>(),
              _impl->clear.detect(findInput("clear")->value()));
  findOutput("error")->setValue(
      _impl->targetId.empty() ? std::string("Choose the layer to draw on.")
      : !_impl->mail->found
          ? std::string("The target has no Drawing component.")
          : std::string());
}

void PhShowDrawingNode::onStart() {
  PhGraphNode::onStart();
  _impl->clear.reset();
}

void PhShowDrawingNode::onStop() {
  _impl->send(nullptr, true);
  PhGraphNode::onStop();
}

PH_REGISTRATION {
  PhType<PhShowDrawingNode>("ShowDrawingNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Drawing")
      .typeMeta(PhMeta::Label, "Show Drawing")
      .typeMeta(PhMeta::Description,
                "Puts a drawing on a Drawing layer of a composite, in place of "
                "the one before, or over it.")
      .property("targetId", &PhShowDrawingNode::targetId,
                &PhShowDrawingNode::setTargetId)
      .meta(PhMeta::Ref, "object")
      .property("keep", &PhShowDrawingNode::keep, &PhShowDrawingNode::setKeep)
      .meta(PhMeta::Description,
            "Each new drawing goes over all the ones before, until clear.");
}
