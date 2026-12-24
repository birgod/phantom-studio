#include "scene/graph/nodes/scene/PhCanvasTouchNode.hpp"

#include "PhEngine.hpp"
#include "core/PhObjectMeta.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "graph/PhGraphPort.hpp"
#include "network/PhTuio.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhPanelFeed.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"

#include <algorithm>
#include <atomic>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace {

using Phase = PhScenePointer::Phase;

// Clear of the machine's own pointers (16 bits, and a finger's from bit 20)
// and of a page's visitors, which are just past 16 bits.
int nextPointer() {
  constexpr uint32_t kFirst = 1u << 17;
  constexpr uint32_t kEnd = 1u << 20;
  static std::atomic<uint32_t> count{0};
  return static_cast<int>(kFirst + count++ % (kEnd - kFirst));
}

} // namespace

struct PhCanvasTouchNode::Impl {
  struct Touch {
    int pointer = 0;
    // What it pressed, read the same way until it lets go; nothing if there
    // was nothing under it.
    std::optional<PhPointerRoute> route;
    PhVector2f at{0.0f, 0.0f}; // on the canvas, in its pixels
  };

  std::string canvas;
  PhTuioArea area;

  bool started = false;
  std::shared_ptr<const void> watch; // which tells the canvas's scene and size
  std::map<int, Touch> touches;      // by the object's id

  static void post(const Touch &touch, Phase phase) {
    if (!touch.route)
      return;
    auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    const auto runtime =
        scenes ? scenes->findRuntimeForSceneId(touch.route->sceneId) : nullptr;
    if (!runtime)
      return;
    PhScenePointer event;
    event.phase = phase;
    event.pointer = touch.pointer;
    event.cameraId = touch.route->cameraId;
    event.layerId = touch.route->layerId;
    event.uv = touch.route->pictureUv(touch.at.x(), touch.at.y());
    event.aspect = touch.route->aspect;
    runtime->postTask([event](PhScene &scene) { scene.pointer(event); });
  }

  void letGoOfAll() {
    for (const auto &[_, touch] : touches)
      post(touch, Phase::Cancel);
    touches.clear();
  }

  void look() {
    letGoOfAll();
    watch = canvas.empty() ? nullptr : PhPanelFeed::watch(canvas);
  }

  void follow(const PhObjectFrame &frame, const PhPanelPicture &picture) {
    std::map<int, Touch> before = std::exchange(touches, {});
    std::vector<std::pair<int, PhVector2f>> there; // on the canvas, 0 to 1
    for (const PhTrackedObject &object : frame.objects)
      if (const auto part = area.surface(object.position))
        there.emplace_back(object.id, *part);
    // ⚠️ Those that are gone first: a control one of them held is free for one
    // that comes in the same step.
    std::erase_if(before, [&](const auto &known) {
      if (std::ranges::find(there, known.first,
                            &std::pair<int, PhVector2f>::first) != there.end())
        return false;
      post(known.second, Phase::Release);
      post(known.second, Phase::Cancel); // it is over nothing any more
      return true;
    });
    for (const auto &[id, part] : there) {
      const PhVector2f at(part.x() * picture.size.x(),
                          part.y() * picture.size.y());
      if (auto known = before.extract(id)) {
        Touch &touch = known.mapped();
        const bool moved = touch.at.x() != at.x() || touch.at.y() != at.y();
        touch.at = at;
        if (moved)
          post(touch, Phase::Move);
        touches.insert(std::move(known));
        continue;
      }
      Touch touch;
      touch.pointer = nextPointer();
      touch.at = at;
      if (part.x() >= 0.0f && part.x() <= 1.0f && part.y() >= 0.0f &&
          part.y() <= 1.0f)
        touch.route =
            PhPointerRoutes::resolve(picture.sceneId, canvas, at.x(), at.y());
      post(touch, Phase::Press);
      touches[id] = std::move(touch);
    }
  }
};

PhCanvasTouchNode::PhCanvasTouchNode() : _impl(std::make_unique<Impl>()) {
  setName("Canvas Touch");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("frame", "objectFrame");
  addOutput("touches", "number");
  addOutput("held", "number");
}

PhCanvasTouchNode::~PhCanvasTouchNode() { _impl->letGoOfAll(); }

const std::string &PhCanvasTouchNode::canvas() const { return _impl->canvas; }
void PhCanvasTouchNode::setCanvas(const std::string &id) {
  if (_impl->canvas == id)
    return;
  _impl->canvas = id;
  if (_impl->started)
    _impl->look();
  notifyPropertyChanged("canvas");
}

PhVector2f PhCanvasTouchNode::areaMin() const { return _impl->area.min; }
void PhCanvasTouchNode::setAreaMin(const PhVector2f &corner) {
  _impl->area.min = corner;
  notifyPropertyChanged("areaMin");
}
PhVector2f PhCanvasTouchNode::areaMax() const { return _impl->area.max; }
void PhCanvasTouchNode::setAreaMax(const PhVector2f &corner) {
  _impl->area.max = corner;
  notifyPropertyChanged("areaMax");
}

void PhCanvasTouchNode::onStart() {
  PhGraphNode::onStart();
  _impl->started = true;
  _impl->look();
}

void PhCanvasTouchNode::onStop() {
  _impl->letGoOfAll();
  _impl->watch.reset();
  _impl->started = false;
  PhGraphNode::onStop();
}

void PhCanvasTouchNode::process() {
  if (!_impl->started)
    return;
  const auto frame = findInput("frame")->value().getAs<PhObjectFrame>();
  // Null until the composite's next step: what is there waits for it.
  const auto picture = PhPanelFeed::latest(_impl->canvas);
  if (!frame)
    _impl->letGoOfAll();
  else if (picture)
    _impl->follow(*frame, *picture);
  size_t held = 0;
  for (const auto &[_, touch] : _impl->touches)
    held += touch.route ? 1 : 0;
  findOutput("touches")->setValue(
      PhVariant(static_cast<double>(_impl->touches.size())));
  findOutput("held")->setValue(PhVariant(static_cast<double>(held)));
}

PH_REGISTRATION {
  using N = PhCanvasTouchNode;
  PhType<N>("CanvasTouchNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Scene")
      .typeMeta(PhMeta::Label, "Canvas Touch")
      .typeMeta(PhMeta::Description,
                "Touches the buttons, faders and scenes on a canvas with what "
                "an Object Sensor follows: the fingers of a TUIO Receiver, or "
                "hands a scanner sees before a wall.")
      .property("canvas", &N::canvas, &N::setCanvas)
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Description, "The canvas of a composite that is touched.")
      .property("areaMin", &N::areaMin, &N::setAreaMin)
      .meta(PhMeta::Description,
            "x and z of where the canvas's top-left corner is.")
      .property("areaMax", &N::areaMax, &N::setAreaMax)
      .meta(PhMeta::Description,
            "x and z of its bottom-right corner. 0, 0 and 1, 1 are the whole "
            "of a TUIO Receiver's surface.");
}
