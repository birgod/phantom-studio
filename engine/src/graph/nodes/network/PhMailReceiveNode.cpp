#include "graph/nodes/network/PhMailReceiveNode.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/run/PhGraphDefinition.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/network/PhMailboxResource.hpp"

#include <deque>

namespace {

// The message a run is for, attachments and all: its event has only what can
// be shown.
struct MailHandoff : PhGraphRunHandoff {
  explicit MailHandoff(std::shared_ptr<const PhReceivedMail> mail)
      : mail(std::move(mail)) {}
  std::shared_ptr<const PhReceivedMail> mail;
};

PhVariant eventOf(const PhReceivedMail &mail) {
  const PhVariant data = phValueFromJson(mail.json()).value_or(PhVariant());
  auto event = std::make_shared<std::map<std::string, PhVariant>>();
  (*event)["from"] = PhVariant(mail.message.from.address);
  (*event)["subject"] = PhVariant(mail.message.subject);
  (*event)["text"] = PhVariant(mail.message.text);
  (*event)["data"] = data;
  (*event)["attachments"] =
      phValueAt(data, "attachments").value_or(PhVariant());
  (*event)["authenticated"] = PhVariant(mail.authenticated);
  return PhVariant(std::move(event));
}

std::shared_ptr<PhImage> firstImage(const PhReceivedMail &mail) {
  for (const auto &attachment : mail.message.attachments) {
    if (!attachment.contentType.starts_with("image/"))
      continue;
    auto decoded = std::make_shared<PhImage>();
    if (PhDecodeImage(reinterpret_cast<const uint8_t *>(attachment.data.data()),
                      attachment.data.size(), *decoded))
      return decoded;
  }
  return nullptr;
}

} // namespace

struct PhMailReceiveNode::Impl {
  PhRef<PhMailboxResource> mailbox;
  std::vector<std::string> from;
  std::string subjectContains;

  std::unique_ptr<PhMailListener> listener;
  std::deque<std::shared_ptr<const PhReceivedMail>> arrived;
  std::string error;

  void listen() {
    listener.reset();
    arrived.clear();
    error.clear();
    if (const auto resource = mailbox.shared())
      listener = resource->listen({from, subjectContains});
    else
      error = "No mailbox: choose a Mailbox asset.";
  }
};

PhMailReceiveNode::PhMailReceiveNode() : _impl(std::make_unique<Impl>()) {
  setName("Mail Receive");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("from", "string");
  addOutput("subject", "string");
  addOutput("text", "string");
  addOutput("data", "json");
  addOutput("attachments", "json");
  addOutput("image", "image");
  addOutput("authenticated", "bool");
  addOutput("waiting", "number");
  addOutput("error", "string");
  addExecOutput("received");
}

PhMailReceiveNode::~PhMailReceiveNode() { onStop(); }

PhRef<PhMailboxResource> PhMailReceiveNode::mailbox() const {
  return _impl->mailbox.shared();
}
void PhMailReceiveNode::setMailbox(PhRef<PhMailboxResource> mailbox) {
  if (_impl->mailbox.shared() == mailbox.shared())
    return;
  _impl->mailbox = mailbox.shared();
  if (_impl->listener)
    _impl->listen();
  notifyPropertyChanged("mailbox");
}

const std::vector<std::string> &PhMailReceiveNode::from() const {
  return _impl->from;
}
void PhMailReceiveNode::setFrom(const std::vector<std::string> &from) {
  if (_impl->from == from)
    return;
  _impl->from = from;
  if (_impl->listener)
    _impl->listen();
  notifyPropertyChanged("from");
}

const std::string &PhMailReceiveNode::subjectContains() const {
  return _impl->subjectContains;
}
void PhMailReceiveNode::setSubjectContains(const std::string &text) {
  if (_impl->subjectContains == text)
    return;
  _impl->subjectContains = text;
  if (_impl->listener)
    _impl->listen();
  notifyPropertyChanged("subjectContains");
}

void PhMailReceiveNode::onStart() {
  PhGraphNode::onStart();
  if (triggerRole() != TriggerRole::GivesEvent)
    _impl->listen();
}

void PhMailReceiveNode::onStop() {
  _impl->arrived.clear();
  _impl->listener.reset();
}

bool PhMailReceiveNode::needsGraphTick() const {
  return _impl->listener != nullptr;
}

void PhMailReceiveNode::give(const PhVariant &event,
                             std::shared_ptr<PhImage> image) {
  using Values = std::map<std::string, PhVariant>;
  const auto values = event.getAs<Values>();
  for (const char *name :
       {"from", "subject", "text", "data", "attachments", "authenticated"}) {
    const auto value = values ? values->find(name) : Values::const_iterator();
    findOutput(name)->setValue(values && value != values->end() ? value->second
                                                                : PhVariant());
  }
  findOutput("image")->setValue(image ? PhVariant(std::move(image))
                                      : PhVariant());
}

void PhMailReceiveNode::startRun(const PhVariant &event) {
  std::shared_ptr<PhImage> image;
  if (const auto graphRun = run())
    if (const auto handoff =
            std::dynamic_pointer_cast<MailHandoff>(graphRun->handoff))
      image = firstImage(*handoff->mail);
  give(event, std::move(image));
  trigger("received");
}

void PhMailReceiveNode::process() {
  if (_impl->listener)
    for (auto &mail : _impl->listener->take())
      _impl->arrived.push_back(std::move(mail));
  // Why the asset cannot watch (a refused login, a folder missing) is the
  // node's error too: what is wired to it is what someone looks at.
  if (const auto resource = _impl->mailbox.shared()) {
    const PhDiagnostic status = resource->status();
    _impl->error =
        status.severity == PhSeverity::Error ? status.message : std::string();
  }
  findOutput("error")->setValue(PhVariant(_impl->error));

  // Each message its own run, all at once; the last one's values stay on
  // the outputs, for the editor to offer as {{ }}.
  if (triggerRole() == TriggerRole::StartsRuns) {
    for (auto &mail : _impl->arrived) {
      const PhVariant event = eventOf(*mail);
      give(event, nullptr);
      startRunFor(event, std::make_shared<MailHandoff>(std::move(mail)));
    }
    _impl->arrived.clear();
  } else if (!_impl->arrived.empty()) {
    const auto mail = std::move(_impl->arrived.front());
    _impl->arrived.pop_front();
    give(eventOf(*mail), firstImage(*mail));
    findOutput("waiting")->setValue(
        PhVariant(static_cast<int64_t>(_impl->arrived.size())));
    trigger("received");
    return;
  }
  findOutput("waiting")->setValue(
      PhVariant(static_cast<int64_t>(_impl->arrived.size())));
}

PH_REGISTRATION {
  PhType<PhMailReceiveNode>("MailReceiveNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta(PhMeta::StartsRuns, true)
      .type_meta("label", std::string("Mail Receive"))
      .type_meta(PhMeta::Description,
                 "Fires for each message a Mailbox takes -- an order, a "
                 "photo sent in, an alert -- with who it is from, its "
                 "subject and text, the first image attached, and the whole "
                 "as JSON (read it with JSON Get). Anyone can write any "
                 "From: look at authenticated before acting on one. In a "
                 "OneShot Graph Scene each message is a run of its own.")
      .property("mailbox", &PhMailReceiveNode::mailbox,
                &PhMailReceiveNode::setMailbox)
      .meta(PhMeta::Description, "The Mailbox asset to take from.")
      .property(
          "from", [](const PhMailReceiveNode &n) { return n.from(); },
          [](PhMailReceiveNode &n, const std::vector<std::string> &v) {
            n.setFrom(v);
          })
      .meta(PhMeta::Description,
            "Only mail from these senders: addresses, or *@example.com for "
            "a domain. All when empty.")
      .property(
          "subjectContains",
          [](const PhMailReceiveNode &n) { return n.subjectContains(); },
          [](PhMailReceiveNode &n, const std::string &v) {
            n.setSubjectContains(v);
          })
      .meta(PhMeta::Description,
            "Only mail whose subject has this in it, any case. All when "
            "empty.");
}
