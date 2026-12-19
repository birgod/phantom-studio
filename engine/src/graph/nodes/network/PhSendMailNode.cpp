#include "graph/nodes/network/PhSendMailNode.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "core/PhString.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphTriggerState.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/network/PhMailSenderResource.hpp"

#include <deque>
#include <future>

#include <nlohmann/json.hpp>

namespace {

// An input nothing is wired to holds no value, which toString() writes as a
// word.
std::string textOn(const PhGraphPort *port) {
  const PhVariant value = port ? port->value() : PhVariant();
  return value.isString() ? value.toString() : std::string();
}

// "a@x, b@x", a JSON array of them, or one per line.
std::vector<std::string> listIn(const std::string &text) {
  std::vector<std::string> items;
  const auto json = nlohmann::json::parse(text, nullptr, false);
  if (json.is_array()) {
    for (const auto &item : json)
      if (item.is_string())
        items.push_back(item.get<std::string>());
    return items;
  }
  std::string current;
  for (const char c : text + "\n") {
    if (c == '\n') {
      const auto item = PhString::trim(current);
      if (!item.empty())
        items.emplace_back(item);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  return items;
}

} // namespace

struct PhSendMailNode::Impl {
  PhRef<PhMailSenderResource> mailer;
  ImageFormat imageFormat = ImageFormat::Jpeg;
  std::string imageName = "image";

  PhGraphTriggerState trigger;
  // Sent and not answered yet, oldest first: answered in order.
  std::deque<std::future<PhMailOutcome>> pending;
  std::string error;
  std::string messageId;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;

  void fail(std::string why) {
    error = std::move(why);
    ++failedPulse;
  }
};

PhSendMailNode::PhSendMailNode() : _impl(std::make_unique<Impl>()) {
  setName("Send Mail");
  // Every frame, so a trigger is taken with that frame's values. Run only
  // because it waits for answers (needsGraphTick), it would hold the trigger
  // back a frame, and the next one would take its place.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("trigger");
  addInput("to", "string");
  addInput("subject", "string");
  addInput("text", "string");
  addInput("html", "string");
  addInput("image", "image");
  addInput("attachments", "string");
  addInput("inReplyTo", "string");
  addOutput("error", "string");
  addOutput("messageId", "string");
  addOutput("waiting", "number");
  addExecOutput("done");
  addExecOutput("failed");
}

PhSendMailNode::~PhSendMailNode() = default;

PhRef<PhMailSenderResource> PhSendMailNode::mailer() const {
  return _impl->mailer.shared();
}
void PhSendMailNode::setMailer(PhRef<PhMailSenderResource> mailer) {
  if (_impl->mailer.shared() == mailer.shared())
    return;
  _impl->mailer = mailer.shared();
  notifyPropertyChanged("mailer");
}

PhSendMailNode::ImageFormat PhSendMailNode::imageFormat() const {
  return _impl->imageFormat;
}
void PhSendMailNode::setImageFormat(ImageFormat format) {
  if (_impl->imageFormat == format)
    return;
  _impl->imageFormat = format;
  notifyPropertyChanged("imageFormat");
}

const std::string &PhSendMailNode::imageName() const {
  return _impl->imageName;
}
void PhSendMailNode::setImageName(const std::string &name) {
  if (_impl->imageName == name)
    return;
  _impl->imageName = name;
  notifyPropertyChanged("imageName");
}

void PhSendMailNode::onStart() {
  PhGraphNode::onStart();
  _impl->trigger.reset();
  _impl->pending.clear();
  _impl->error.clear();
  _impl->messageId.clear();
}

bool PhSendMailNode::needsGraphTick() const { return !_impl->pending.empty(); }

void PhSendMailNode::process() {
  auto *trigger = findInput("trigger");
  if (trigger && _impl->trigger.detect(trigger->value())) {
    const auto mailer = _impl->mailer.shared();
    PhMailMessage message;
    for (const auto &item : listIn(textOn(findInput("to"))))
      for (auto &address : phParseMailAddresses(item))
        message.to.push_back(std::move(address));
    message.subject = textOn(findInput("subject"));
    // A reply: to its sender, "Re: " its subject, in its thread, unless
    // the inputs say otherwise.
    if (const std::string original = textOn(findInput("inReplyTo"));
        !original.empty()) {
      PhMailMessage reply = phMailReply(phMailFromJson(original));
      if (message.to.empty())
        message.to = std::move(reply.to);
      if (message.subject.empty())
        message.subject = std::move(reply.subject);
      message.inReplyTo = std::move(reply.inReplyTo);
      message.references = std::move(reply.references);
    }
    message.text = textOn(findInput("text"));
    message.html = textOn(findInput("html"));

    std::string why;
    if (auto *port = findInput("image")) {
      if (const auto image = port->value().getAs<PhImage>()) {
        const bool png = _impl->imageFormat == ImageFormat::Png;
        PhByteArray encoded;
        if (PhEncodeImage(*image, png ? "png" : "jpg", encoded) &&
            !encoded.empty()) {
          PhMailAttachment attachment;
          attachment.name = (_impl->imageName.empty() ? std::string("image")
                                                      : _impl->imageName) +
                            (png ? ".png" : ".jpg");
          attachment.contentType = png ? "image/png" : "image/jpeg";
          attachment.data.assign(reinterpret_cast<const char *>(encoded.data()),
                                 encoded.size());
          message.attachments.push_back(std::move(attachment));
        } else {
          why = "The image could not be encoded.";
        }
      }
    }
    for (const auto &path : listIn(textOn(findInput("attachments")))) {
      if (!why.empty())
        break;
      if (auto attachment = PhMailSenderResource::attachmentFrom(path, why))
        message.attachments.push_back(std::move(*attachment));
    }

    if (!mailer)
      _impl->fail("No mailer: choose a Mail Sender asset.");
    else if (!why.empty())
      _impl->fail(why);
    else if (message.to.empty())
      _impl->fail("No recipient: wire to.");
    else
      _impl->pending.push_back(mailer->submit(std::move(message)));
  }

  while (!_impl->pending.empty() &&
         _impl->pending.front().wait_for(std::chrono::seconds(0)) ==
             std::future_status::ready) {
    PhMailOutcome outcome = _impl->pending.front().get();
    _impl->pending.pop_front();
    // A message taken while some recipients were refused is done, and says
    // who in its error.
    _impl->error = std::move(outcome.error);
    if (outcome.ok)
      _impl->messageId = std::move(outcome.messageId);
    ++(outcome.ok ? _impl->donePulse : _impl->failedPulse);
  }

  findOutput("error")->setValue(PhVariant(_impl->error));
  findOutput("messageId")->setValue(PhVariant(_impl->messageId));
  findOutput("waiting")->setValue(
      PhVariant(static_cast<int64_t>(_impl->pending.size())));
  if (_impl->donePulse > 0)
    findOutput("done")->setValue(PhVariant(_impl->donePulse));
  if (_impl->failedPulse > 0)
    findOutput("failed")->setValue(PhVariant(_impl->failedPulse));
}

PH_REGISTRATION {
  PhType<PhSendMailNode>("SendMailNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("Send Mail"))
      .type_meta(PhMeta::Description,
                 "Sends a mail through a Mail Sender when triggered -- a "
                 "visitor's photo, an alert: to, subject, text and html from "
                 "its inputs, an image attached. Wire a Mail Receive's data "
                 "to inReplyTo to answer it. It does not wait, and what is "
                 "sent goes in order.")
      .begin_enum<PhSendMailNode::ImageFormat>("MailImageFormat")
      .value("Jpeg", PhSendMailNode::ImageFormat::Jpeg)
      .value("Png", PhSendMailNode::ImageFormat::Png)
      .end_enum()
      .property("mailer", &PhSendMailNode::mailer, &PhSendMailNode::setMailer)
      .meta(PhMeta::Description, "The Mail Sender asset to send with.")
      .property(
          "imageFormat",
          [](const PhSendMailNode &n) {
            return static_cast<int>(n.imageFormat());
          },
          [](PhSendMailNode &n, int v) {
            n.setImageFormat(static_cast<PhSendMailNode::ImageFormat>(v));
          })
      .meta(PhMeta::Enum, "MailImageFormat")
      .meta(PhMeta::Description,
            "How the image input is attached: Jpeg (small, for photos) or "
            "Png (exact, for screens and diagrams).")
      .property(
          "imageName", [](const PhSendMailNode &n) { return n.imageName(); },
          [](PhSendMailNode &n, const std::string &v) { n.setImageName(v); })
      .meta(PhMeta::Description,
            "The attached image's file name, without its extension.");
}
