#include "scene/graph/nodes/network/PhWebhookReceiveNode.hpp"

#include "network/PhWebhook.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/network/PhWebhookReceiverResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphValue.hpp"

#include <deque>

#include <nlohmann/json.hpp>

namespace {

PhVariant objectOf(const std::map<std::string, std::string> &fields) {
  auto object = std::make_shared<std::map<std::string, PhVariant>>();
  for (const auto &[name, value] : fields)
    (*object)[name] = PhVariant(value);
  return PhVariant(std::move(object));
}

} // namespace

struct PhWebhookReceiveNode::Impl {
  PhRef<PhWebhookReceiverResource> webhook;
  std::vector<std::string> events;

  std::unique_ptr<PhWebhookListener> listener;
  std::deque<PhWebhookListener::Taken> arrived;
  PhWebhookListener::Taken current;
  std::string error;
  uint64_t replySeen = 0;

  void listen() {
    listener.reset();
    arrived.clear();
    error.clear();
    if (const auto resource = webhook.shared())
      listener = resource->listen(events);
    else
      error = "No webhook: choose a Webhook Receiver asset.";
  }

  // A call nothing answered gets the plain answer as the next comes out.
  void letGo() {
    if (current.reply && current.reply->isOpen())
      current.reply->answer(200, R"({"ok":true})", "application/json");
  }
};

PhWebhookReceiveNode::PhWebhookReceiveNode() : _impl(std::make_unique<Impl>()) {
  setName("Webhook Receive");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("reply");
  addInput("status", "number");
  addInput("response", "string");
  addOutput("event", "string");
  addOutput("data", "json");
  addOutput("body", "string");
  addOutput("query", "json");
  addOutput("headers", "json");
  addOutput("id", "string");
  addOutput("waiting", "number");
  addOutput("error", "string");
  addExecOutput("received");
}

PhWebhookReceiveNode::~PhWebhookReceiveNode() { onStop(); }

PhRef<PhWebhookReceiverResource> PhWebhookReceiveNode::webhook() const {
  return _impl->webhook.shared();
}
void PhWebhookReceiveNode::setWebhook(
    PhRef<PhWebhookReceiverResource> webhook) {
  if (_impl->webhook.shared() == webhook.shared())
    return;
  _impl->webhook = webhook.shared();
  if (_impl->listener)
    _impl->listen();
  notifyPropertyChanged("webhook");
}

const std::vector<std::string> &PhWebhookReceiveNode::events() const {
  return _impl->events;
}
void PhWebhookReceiveNode::setEvents(const std::vector<std::string> &events) {
  if (_impl->events == events)
    return;
  _impl->events = events;
  if (_impl->listener)
    _impl->listen();
  notifyPropertyChanged("events");
}

void PhWebhookReceiveNode::onStart() {
  PhGraphNode::onStart();
  _impl->replySeen = findInput("reply")->revision();
  _impl->current = {};
  _impl->listen();
}

void PhWebhookReceiveNode::onStop() {
  _impl->letGo();
  for (auto &waiting : _impl->arrived)
    if (waiting.reply)
      waiting.reply->answer(503, R"({"error":"stopped"})", "application/json");
  _impl->arrived.clear();
  _impl->current = {};
  _impl->listener.reset();
}

bool PhWebhookReceiveNode::needsGraphTick() const {
  return _impl->listener != nullptr;
}

void PhWebhookReceiveNode::process() {
  if (_impl->listener)
    for (auto &taken : _impl->listener->take())
      _impl->arrived.push_back(std::move(taken));
  // Why the asset cannot serve (a port taken, a secret missing) is the
  // node's error too: what is wired to it is what someone looks at.
  if (const auto resource = _impl->webhook.shared()) {
    const PhDiagnostic status = resource->getStatus();
    _impl->error =
        status.severity == PhSeverity::Error ? status.message : std::string();
  }

  const uint64_t pulse = findInput("reply")->revision();
  if (pulse != _impl->replySeen) {
    _impl->replySeen = pulse;
    if (_impl->current.reply) {
      const PhVariant status = findInput("status")->value();
      const int code = status.isValid() && status.toInteger() >= 100
                           ? static_cast<int>(status.toInteger())
                           : 200;
      const std::string body = phValueText(findInput("response")->value());
      // JSON when it reads as JSON, text otherwise.
      const bool json = nlohmann::json::accept(body);
      _impl->current.reply->answer(code, body,
                                   json ? "application/json" : "text/plain");
    }
  }

  // One a frame; a call waiting for the graph's answer holds the next back.
  const bool answered =
      !_impl->current.reply || !_impl->current.reply->isOpen();
  if (answered && !_impl->arrived.empty()) {
    _impl->current = std::move(_impl->arrived.front());
    _impl->arrived.pop_front();
    const PhWebhookDelivery &d = _impl->current.delivery;
    findOutput("event")->setValue(PhVariant(d.event));
    findOutput("data")->setValue(
        phValueFromJson(phWebhookData(d)).value_or(PhVariant(d.body)));
    findOutput("body")->setValue(PhVariant(d.body));
    findOutput("query")->setValue(objectOf(d.query));
    findOutput("headers")->setValue(objectOf(d.headers));
    findOutput("id")->setValue(PhVariant(d.id));
    findOutput("waiting")->setValue(
        PhVariant(static_cast<int64_t>(_impl->arrived.size())));
    findOutput("error")->setValue(PhVariant(_impl->error));
    trigger("received");
    return;
  }
  findOutput("waiting")->setValue(
      PhVariant(static_cast<int64_t>(_impl->arrived.size())));
  findOutput("error")->setValue(PhVariant(_impl->error));
}

PH_REGISTRATION {
  PhType<PhWebhookReceiveNode>("WebhookReceiveNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta("label", std::string("Webhook Receive"))
      .type_meta(PhMeta::Description,
                 "Fires for each call a Webhook Receiver takes -- a GitHub "
                 "push, a payment, an n8n workflow's end -- with its event "
                 "and what it carried as data. With the "
                 "asset's reply FromGraph, the caller waits for reply.")
      .property("webhook", &PhWebhookReceiveNode::webhook,
                &PhWebhookReceiveNode::setWebhook)
      .meta(PhMeta::Description, "The Webhook Receiver asset to take from.")
      .property(
          "events", [](const PhWebhookReceiveNode &n) { return n.events(); },
          [](PhWebhookReceiveNode &n, const std::vector<std::string> &v) {
            n.setEvents(v);
          })
      .meta(PhMeta::Description,
            "Only calls of these events (push, payment_intent.succeeded); "
            "all when empty.");
}
