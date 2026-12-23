#include "scene/graph/nodes/network/PhCanvasPageNode.hpp"

#include "PhEngine.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "network/PhHttpPendingReply.hpp"
#include "network/PhPanelPage.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/network/PhWebPageResource.hpp"
#include "scene/PhPanelFeed.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <vector>

#include <nlohmann/json.hpp>

namespace {

using Clock = std::chrono::steady_clock;
using Json = nlohmann::json;
using Phase = PhScenePointer::Phase;

// An answer is held back for so long while there is nothing new, and a visitor
// not heard of for so long is gone, with whatever they held.
constexpr auto kHeld = std::chrono::seconds(4);
constexpr auto kGone = std::chrono::seconds(9);
constexpr int kFingers = 16; // of one visitor
constexpr size_t kMostVisitors = 64;
constexpr size_t kMostEvents = 256;
constexpr size_t kLongestText = 4096;

std::string randomToken() {
  std::random_device random;
  std::string token;
  for (int i = 0; i < 4; ++i)
    token += std::format("{:08x}", random());
  return token;
}

void postTo(const std::string &sceneId, std::function<void(PhScene &)> task) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  if (const auto runtime =
          scenes ? scenes->findRuntimeForSceneId(sceneId) : nullptr)
    runtime->postTask(std::move(task));
}

void answer(PhHttpPendingReply &reply, int status, const Json &json) {
  reply.answer(status,
               json.dump(-1, ' ', false, Json::error_handler_t::replace),
               "application/json");
}

} // namespace

struct PhCanvasPageNode::Impl {
  struct Visitor {
    int number = 0; // their fingers are 16 of the pointers from there
    Clock::time_point seen;
    std::map<int, std::string> held; // a finger, and the layer it presses
  };
  struct Waiting {
    uint64_t since = 0;
    Clock::time_point until;
    std::shared_ptr<PhHttpPendingReply> reply;
  };
  struct Shown {
    PhPanelPicture::Control control;
    uint64_t version = 0; // when it became this
  };

  PhRef<PhWebPageResource> page;
  std::string canvas;
  std::string title = "Panel";

  bool started = false;
  std::string token;
  std::unique_ptr<PhWebPageListener> listener;
  std::shared_ptr<const void> watch;
  std::string error;

  uint64_t version = 1;
  std::string sceneId;
  PhVector2f size{0.0f, 0.0f};
  std::vector<std::string> order;
  uint64_t orderVersion = 0;
  std::map<std::string, Shown> shown;
  std::shared_ptr<const PhPanelPicture> taken;

  std::map<std::string, Visitor> visitors;
  std::set<int> numbers;
  std::vector<Waiting> waiting;

  void listen() {
    listener.reset();
    if (const auto resource = page.shared())
      listener = resource->listen(phPanelPageHtml(title, token));
  }

  void look() {
    letGoOfAll();
    watch = canvas.empty() ? nullptr : PhPanelFeed::watch(canvas);
    taken.reset();
    shown.clear();
    order.clear();
    size = {0.0f, 0.0f};
    orderVersion = ++version;
  }

  void pointer(const std::string &layerId, Phase phase, int pointer, float x,
               float y) {
    if (sceneId.empty())
      return;
    PhScenePointer event;
    event.phase = phase;
    event.pointer = pointer;
    event.layerId = layerId;
    if (phase == Phase::Scroll)
      event.scroll = {0.0f, y};
    else
      event.uv = {x, y};
    postTo(sceneId, [event](PhScene &scene) { scene.pointer(event); });
  }

  // Clear of the machine's own pointers, whose numbers are 16 bits.
  static int pointerOf(const Visitor &visitor, int finger) {
    return (1 << 16) + visitor.number * kFingers + finger;
  }

  void letGo(Visitor &visitor) {
    for (const auto &[finger, layer] : visitor.held)
      pointer(layer, Phase::Cancel, pointerOf(visitor, finger), 0.0f, 0.0f);
    visitor.held.clear();
  }
  void letGoOfAll() {
    for (auto &[_, visitor] : visitors)
      letGo(visitor);
  }

  Visitor *visitor(const std::string &session) {
    if (const auto found = visitors.find(session); found != visitors.end())
      return &found->second;
    if (session.empty() || session.size() > 64 ||
        visitors.size() >= kMostVisitors)
      return nullptr;
    int number = 0;
    while (numbers.contains(number))
      ++number;
    numbers.insert(number);
    Visitor &made = visitors[session];
    made.number = number;
    return &made;
  }

  void take(const std::shared_ptr<const PhPanelPicture> &picture) {
    if (!picture || picture == taken)
      return;
    taken = picture;
    sceneId = picture->sceneId;
    const uint64_t next = version + 1;
    bool changed = picture->size != size;
    size = picture->size;
    std::vector<std::string> now;
    for (const auto &control : picture->controls) {
      now.push_back(control.layerId);
      Shown &last = shown[control.layerId];
      if (last.version != 0 && last.control.isAs(control))
        continue;
      last.control = control;
      last.version = next;
      changed = true;
    }
    if (now != order) {
      order = std::move(now);
      orderVersion = next;
      std::erase_if(shown, [&](const auto &entry) {
        return std::ranges::find(order, entry.first) == order.end();
      });
      changed = true;
    }
    if (changed)
      version = next;
  }

  Json newsSince(uint64_t since) const {
    Json out;
    out["version"] = version;
    if (since >= version)
      return out;
    out["size"] = {size.x(), size.y()};
    if (orderVersion > since)
      out["order"] = order;
    Json items = Json::array();
    for (const std::string &id : order) {
      const auto &[control, changedAt] = shown.at(id);
      if (changedAt <= since)
        continue;
      Json one;
      one["id"] = id;
      one["m"] = control.place.m;
      one["w"] = control.size.x();
      one["h"] = control.size.y();
      one["o"] = control.opacity;
      one["p"] = control.takesPointer;
      one["x"] = control.takesText;
      one["a"] = control.isOpen;
      if (control.takesText)
        one["v"] = control.text;
      if (!control.places.empty()) {
        Json places = Json::array();
        for (const auto &place : control.places)
          places.push_back({place.rect.x(), place.rect.y(), place.rect.width(),
                            place.rect.height(), place.name, place.text});
        one["f"] = std::move(places);
      }
      one["look"] = control.look ? Json::parse(*control.look, nullptr, false)
                                 : Json::array();
      items.push_back(std::move(one));
    }
    out["items"] = std::move(items);
    return out;
  }

  void events(Visitor &from, const std::string &text) {
    const Json list = Json::parse(text, nullptr, false);
    if (!list.is_array() || !taken)
      return;
    size_t many = 0;
    for (const Json &event : list) {
      if (++many > kMostEvents)
        return;
      if (!event.is_array() || event.size() != 5 || !event[0].is_string() ||
          !event[1].is_string() || !event[2].is_number_integer() ||
          !event[3].is_number() || !event[4].is_number())
        continue;
      const auto layer = event[0].get<std::string>();
      const auto phase = event[1].get<std::string>();
      const auto finger = event[2].get<int64_t>();
      const auto x = static_cast<float>(event[3].get<double>());
      const auto y = static_cast<float>(event[4].get<double>());
      if (finger < 0 || finger >= kFingers || !std::isfinite(x) ||
          !std::isfinite(y) || std::abs(x) > 1e4f || std::abs(y) > 1e4f)
        continue;
      const auto n = static_cast<int>(finger);
      const int number = pointerOf(from, n);
      const auto held = from.held.find(n);
      if (phase == "d" || phase == "w") {
        const auto *control = taken->find(layer);
        if (!control || !control->takesPointer)
          continue;
        if (phase == "w") {
          pointer(layer, Phase::Scroll, number, x, std::clamp(y, -3.0f, 3.0f));
          continue;
        }
        if (held != from.held.end())
          pointer(held->second, Phase::Cancel, number, 0.0f, 0.0f);
        from.held[n] = layer;
        pointer(layer, Phase::Press, number, x, y);
        continue;
      }
      if (held == from.held.end())
        continue;
      pointer(held->second,
              phase == "m"   ? Phase::Move
              : phase == "u" ? Phase::Release
                             : Phase::Cancel,
              number, x, y);
      if (phase != "m")
        from.held.erase(held);
    }
  }

  // Into the control, or into the place of it that is named.
  void typed(const std::string &layer, const std::string &place,
             std::string text) {
    const auto *control = taken ? taken->find(layer) : nullptr;
    if (!control || text.size() > kLongestText ||
        (place.empty()
             ? !control->takesText
             : std::ranges::none_of(control->places, [&](const auto &each) {
                 return each.name == place;
               })))
      return;
    postTo(sceneId, [layer, place, text = std::move(text)](PhScene &scene) {
      auto *node = dynamic_cast<PhLayer *>(scene.findObjectById(layer));
      if (!node || scene.sceneState() != PhScene::SceneState::Running)
        return;
      for (auto *component : node->allComponents())
        if (auto *field = dynamic_cast<PhControlLayerComponent *>(component);
            field && field->isEnabled() && field->takesText()) {
          if (place.empty())
            field->typed(text);
          else
            field->typedAt(place, text);
          return;
        }
    });
  }

  void take(PhWebPageTaken sent, Clock::time_point now) {
    auto &fields = sent.submission.fields;
    const auto field = [&](const char *name) {
      const auto found = fields.find(name);
      return found == fields.end() ? std::string() : found->second;
    };
    if (!sent.submission.json || field("token") != token) {
      answer(*sent.reply, 409, {{"error", "Load the page again."}});
      return;
    }
    Visitor *from = visitor(field("session"));
    if (!from) {
      answer(*sent.reply, 503, {{"error", "Too many are here."}});
      return;
    }
    from->seen = now;
    if (fields.contains("since")) {
      const Json since = Json::parse(field("since"), nullptr, false);
      waiting.push_back({since.is_number_unsigned() ? since.get<uint64_t>() : 0,
                         now + kHeld, std::move(sent.reply)});
      return;
    }
    if (fields.contains("events"))
      events(*from, field("events"));
    else if (fields.contains("layer"))
      typed(field("layer"), field("place"), field("text"));
    answer(*sent.reply, 200, Json::object());
  }

  void tellWaiting(Clock::time_point now) {
    // Of one version there is one answer, however many wait for it.
    std::map<uint64_t, Json> answers;
    std::erase_if(waiting, [&](const Waiting &one) {
      if (!one.reply->isOpen())
        return true;
      // One that knows of more than there is was here before the last look.
      const uint64_t since = one.since > version ? 0 : one.since;
      if (!taken || (since == version && now < one.until)) {
        if (now < one.until)
          return false;
        answer(*one.reply, 200, Json::object());
        return true;
      }
      auto known = answers.find(since);
      if (known == answers.end())
        known = answers.emplace(since, newsSince(since)).first;
      answer(*one.reply, 200, known->second);
      return true;
    });
  }
};

PhCanvasPageNode::PhCanvasPageNode() : _impl(std::make_unique<Impl>()) {
  setName("Canvas Page");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("visitors", "number");
  addOutput("error", "string");
}

PhCanvasPageNode::~PhCanvasPageNode() { onStop(); }

PhRef<PhWebPageResource> PhCanvasPageNode::page() const {
  return _impl->page.shared();
}
void PhCanvasPageNode::setPage(PhRef<PhWebPageResource> page) {
  if (_impl->page.shared() == page.shared())
    return;
  _impl->page = page.shared();
  if (_impl->started)
    _impl->listen();
  notifyPropertyChanged("page");
}

const std::string &PhCanvasPageNode::canvas() const { return _impl->canvas; }
void PhCanvasPageNode::setCanvas(const std::string &id) {
  if (_impl->canvas == id)
    return;
  _impl->canvas = id;
  if (_impl->started)
    _impl->look();
  notifyPropertyChanged("canvas");
}

const std::string &PhCanvasPageNode::title() const { return _impl->title; }
void PhCanvasPageNode::setTitle(const std::string &title) {
  if (_impl->title == title)
    return;
  _impl->title = title;
  if (_impl->listener)
    _impl->listener->setPage(phPanelPageHtml(title, _impl->token));
  notifyPropertyChanged("title");
}

void PhCanvasPageNode::onStart() {
  PhGraphNode::onStart();
  // Another each time: a page of the last run has other versions.
  _impl->token = randomToken();
  _impl->started = true;
  _impl->look();
  _impl->listen();
}

void PhCanvasPageNode::onStop() {
  _impl->letGoOfAll();
  _impl->visitors.clear();
  _impl->numbers.clear();
  for (const auto &one : _impl->waiting)
    answer(*one.reply, 503, {{"error", "Stopped."}});
  _impl->waiting.clear();
  _impl->listener.reset();
  _impl->watch.reset();
  _impl->taken.reset();
  _impl->started = false;
}

bool PhCanvasPageNode::needsGraphTick() const { return _impl->started; }

void PhCanvasPageNode::process() {
  if (!_impl->started)
    return;
  const auto now = Clock::now();
  _impl->take(PhPanelFeed::latest(_impl->canvas));
  if (_impl->listener)
    for (auto &sent : _impl->listener->take())
      _impl->take(std::move(sent), now);
  std::erase_if(_impl->visitors, [&](auto &entry) {
    if (now - entry.second.seen < kGone)
      return false;
    _impl->letGo(entry.second);
    _impl->numbers.erase(entry.second.number);
    return true;
  });
  _impl->tellWaiting(now);

  std::string error;
  if (const auto resource = _impl->page.shared()) {
    const PhDiagnostic status = resource->status();
    if (status.severity == PhSeverity::Error)
      error = status.message;
  } else {
    error = "No page: choose a Web Page asset.";
  }
  if (error.empty() && _impl->canvas.empty())
    error = "No canvas: choose the one whose controls it shows.";
  findOutput("visitors")
      ->setValue(PhVariant(static_cast<double>(_impl->visitors.size())));
  findOutput("error")->setValue(PhVariant(error));
}

PH_REGISTRATION {
  PhType<PhCanvasPageNode>("CanvasPageNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Canvas Page")
      .typeMeta(PhMeta::Description,
                "The controls laid out on a canvas -- buttons, sliders, "
                "meters -- as a page, to be touched from a phone or a tablet. "
                "A page of a Variables asset needs none: Control Panel.")
      .property("page", &PhCanvasPageNode::page, &PhCanvasPageNode::setPage)
      .meta(PhMeta::Description,
            "The Web Page asset to serve it at, which also says who may.")
      .property("canvas", &PhCanvasPageNode::canvas,
                &PhCanvasPageNode::setCanvas)
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Description,
            "The canvas of a composite whose controls it shows.")
      .property("title", &PhCanvasPageNode::title, &PhCanvasPageNode::setTitle)
      .meta(PhMeta::Description, "What the browser calls it.");
}
