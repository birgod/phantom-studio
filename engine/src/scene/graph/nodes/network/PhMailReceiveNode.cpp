#include "scene/graph/nodes/network/PhMailReceiveNode.hpp"

#include "core/PhImage.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/network/PhMailboxResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <deque>

#include <nlohmann/json.hpp>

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
  addOutput("data", "string");
  addOutput("attachments", "string");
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
  _impl->listen();
}

void PhMailReceiveNode::onStop() {
  _impl->arrived.clear();
  _impl->listener.reset();
}

bool PhMailReceiveNode::needsGraphTick() const {
  return _impl->listener != nullptr;
}

void PhMailReceiveNode::process() {
  if (_impl->listener)
    for (auto &mail : _impl->listener->take())
      _impl->arrived.push_back(std::move(mail));
  // Why the asset cannot watch (a refused login, a folder missing) is the
  // node's error too: what is wired to it is what someone looks at.
  if (const auto resource = _impl->mailbox.shared()) {
    const PhDiagnostic status = resource->getStatus();
    _impl->error =
        status.severity == PhSeverity::Error ? status.message : std::string();
  }

  if (!_impl->arrived.empty()) {
    const auto mail = std::move(_impl->arrived.front());
    _impl->arrived.pop_front();
    const std::string data = mail->json();
    const auto json = nlohmann::json::parse(data);
    findOutput("from")->setValue(PhVariant(mail->message.from.address));
    findOutput("subject")->setValue(PhVariant(mail->message.subject));
    findOutput("text")->setValue(PhVariant(mail->message.text));
    findOutput("data")->setValue(PhVariant(data));
    findOutput("attachments")
        ->setValue(PhVariant(json["attachments"].dump(
            -1, ' ', false, nlohmann::json::error_handler_t::replace)));
    std::shared_ptr<PhImage> image;
    for (const auto &attachment : mail->message.attachments) {
      if (!attachment.contentType.starts_with("image/"))
        continue;
      auto decoded = std::make_shared<PhImage>();
      if (decoded->load(
              reinterpret_cast<const uint8_t *>(attachment.data.data()),
              attachment.data.size())) {
        image = std::move(decoded);
        break;
      }
    }
    findOutput("image")->setValue(image ? PhVariant(image) : PhVariant());
    findOutput("authenticated")->setValue(PhVariant(mail->authenticated));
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
  PhType<PhMailReceiveNode>("MailReceiveNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta("label", std::string("Mail Receive"))
      .type_meta(PhMeta::Description,
                 "Fires for each message a Mailbox takes -- an order, a "
                 "photo sent in, an alert -- with who it is from, its "
                 "subject and text, the first image attached, and the whole "
                 "as JSON (read it with JSON Get). Anyone can write any "
                 "From: look at authenticated before acting on one.")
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
