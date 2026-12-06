#include "scene/graph/nodes/network/PhWebhookSendNode.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/network/PhWebhookSenderResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphTriggerState.hpp"

#include <deque>
#include <future>

namespace {

// An input nothing is wired to holds no value, which toString() writes as a
// word.
std::string textOn(const PhGraphPort *port) {
  const PhVariant value = port ? port->value() : PhVariant();
  return value.isString() ? value.toString() : std::string();
}

} // namespace

struct PhWebhookSendNode::Impl {
  PhRef<PhWebhookSenderResource> webhook;

  PhGraphTriggerState trigger;
  // Sent and not answered yet, oldest first: answered in order.
  std::deque<std::future<PhWebhookOutcome>> pending;
  int status = 0;
  std::string response;
  std::string error;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhWebhookSendNode::PhWebhookSendNode() : _impl(std::make_unique<Impl>()) {
  setName("Webhook Send");
  // Every frame, so a trigger is taken with that frame's values. Run only
  // because it waits for answers (needsGraphTick), it would hold the trigger
  // back a frame, and the next one would take its place.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("trigger");
  addInput("body", "string");
  addInput("text", "string");
  addOutput("status", "number");
  addOutput("response", "string");
  addOutput("error", "string");
  addOutput("waiting", "number");
  addExecOutput("done");
  addExecOutput("failed");
}

PhWebhookSendNode::~PhWebhookSendNode() = default;

PhRef<PhWebhookSenderResource> PhWebhookSendNode::webhook() const {
  return _impl->webhook.shared();
}
void PhWebhookSendNode::setWebhook(PhRef<PhWebhookSenderResource> webhook) {
  if (_impl->webhook.shared() == webhook.shared())
    return;
  _impl->webhook = webhook.shared();
  notifyPropertyChanged("webhook");
}

void PhWebhookSendNode::onStart() {
  PhGraphNode::onStart();
  _impl->trigger.reset();
  _impl->pending.clear();
  _impl->status = 0;
  _impl->response.clear();
  _impl->error.clear();
}

bool PhWebhookSendNode::needsGraphTick() const {
  return !_impl->pending.empty();
}

void PhWebhookSendNode::process() {
  auto *trigger = findInput("trigger");
  if (trigger && _impl->trigger.detect(trigger->value())) {
    const std::string body = textOn(findInput("body"));
    const std::string text = textOn(findInput("text"));
    const auto webhook = _impl->webhook.shared();
    if (!webhook) {
      _impl->error = "No webhook: choose a Webhook Sender asset.";
      ++_impl->failedPulse;
    } else if (body.empty() && text.empty()) {
      _impl->error = "Nothing to send: wire its body or its text.";
      ++_impl->failedPulse;
    } else {
      _impl->pending.push_back(
          webhook->submit(body.empty() ? webhook->bodyOf(text) : body));
    }
  }

  while (!_impl->pending.empty() &&
         _impl->pending.front().wait_for(std::chrono::seconds(0)) ==
             std::future_status::ready) {
    PhWebhookOutcome outcome = _impl->pending.front().get();
    _impl->pending.pop_front();
    _impl->status = outcome.status;
    _impl->response = std::move(outcome.response);
    _impl->error = std::move(outcome.error);
    ++(outcome.ok ? _impl->donePulse : _impl->failedPulse);
  }

  findOutput("status")->setValue(PhVariant(_impl->status));
  findOutput("response")->setValue(PhVariant(_impl->response));
  findOutput("error")->setValue(PhVariant(_impl->error));
  findOutput("waiting")->setValue(
      PhVariant(static_cast<int64_t>(_impl->pending.size())));
  if (_impl->donePulse > 0)
    findOutput("done")->setValue(PhVariant(_impl->donePulse));
  if (_impl->failedPulse > 0)
    findOutput("failed")->setValue(PhVariant(_impl->failedPulse));
}

PH_REGISTRATION {
  PhType<PhWebhookSendNode>("WebhookSendNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("Webhook Send"))
      .type_meta(PhMeta::Description,
                 "Sends to a Webhook Sender when triggered -- a detection to "
                 "Slack, a reading to n8n: its body as it is, or its text in "
                 "the shape the asset's format says. It does not wait, and "
                 "what is sent goes in order.")
      .property("webhook", &PhWebhookSendNode::webhook,
                &PhWebhookSendNode::setWebhook)
      .meta(PhMeta::Description, "The Webhook Sender asset to send with.");
}
