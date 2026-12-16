#include "scene/graph/nodes/ai/PhChatTriggerNode.hpp"

#include "network/PhHttpPendingReply.hpp"
#include "network/PhWebPage.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/network/PhWebPageResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphRun.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/run/PhGraphDefinition.hpp"

#include <deque>
#include <format>
#include <map>
#include <random>

#include <nlohmann/json.hpp>

namespace {

// Of the messages asked through ask(), how many answers are kept.
constexpr size_t kAnswersKept = 100;

struct Asked {
  std::string message;
  std::string session;
  std::shared_ptr<PhHttpPendingReply> reply;
};

std::string newId() {
  static std::mt19937_64 random{std::random_device{}()};
  return std::format("{:016x}", random());
}

PhVariant eventOf(const Asked &asked) {
  auto event = std::make_shared<std::map<std::string, PhVariant>>();
  (*event)["message"] = PhVariant(asked.message);
  (*event)["session"] = PhVariant(asked.session);
  return PhVariant(std::move(event));
}

void answer(PhHttpPendingReply &reply, const std::string &text) {
  reply.answer(200, nlohmann::json({{"answer", text}}).dump(),
               "application/json");
}

void refuse(PhHttpPendingReply &reply, int status, const std::string &why) {
  reply.answer(status, nlohmann::json({{"error", why}}).dump(),
               "application/json");
}

// A run's sender: what the run did not answer is answered as it ends.
class ChatHandoff : public PhGraphRunHandoff {
public:
  explicit ChatHandoff(std::shared_ptr<PhHttpPendingReply> reply)
      : reply(std::move(reply)) {}

  void ended(const PhGraphRunInfo &info) override {
    if (!reply->isOpen())
      return;
    switch (info.state) {
    case PhGraphRunState::Failed:
      refuse(*reply, 500, info.error);
      break;
    case PhGraphRunState::Stopped:
      refuse(*reply, 503, "stopped");
      break;
    default:
      refuse(*reply, 500,
             "The workflow ended without answering: wire the answer to the "
             "Chat Trigger's reply.");
    }
  }

  std::shared_ptr<PhHttpPendingReply> reply;
};

} // namespace

struct PhChatTriggerNode::Impl {
  PhRef<PhWebPageResource> page;
  std::string title = "Chat";
  std::string greeting;

  std::unique_ptr<PhWebPageListener> listener;
  std::deque<Asked> arrived;
  Asked current;
  std::string error;
  uint64_t replySeen = 0;
  bool givesEvent = false;
  bool started = false;

  std::map<std::string, std::shared_ptr<PhHttpPendingReply>> answers;
  std::deque<std::string> answerOrder;

  std::string html() const { return phChatPageHtml(title, greeting); }

  void listen() {
    listener.reset();
    error.clear();
    if (const auto resource = page.shared())
      listener = resource->listen(html());
  }

  void letGo() {
    if (!givesEvent && current.reply && current.reply->isOpen())
      refuse(*current.reply, 500, "No answer came.");
  }
};

PhChatTriggerNode::PhChatTriggerNode() : _impl(std::make_unique<Impl>()) {
  setName("Chat Trigger");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("reply");
  addInput("answer", "string");
  addOutput("message", "string");
  addOutput("session", "string");
  addOutput("error", "string");
  addExecOutput("received");
}

PhChatTriggerNode::~PhChatTriggerNode() { onStop(); }

PhRef<PhWebPageResource> PhChatTriggerNode::page() const {
  return _impl->page.shared();
}
void PhChatTriggerNode::setPage(PhRef<PhWebPageResource> page) {
  if (_impl->page.shared() == page.shared())
    return;
  _impl->page = page.shared();
  if (_impl->started && !_impl->givesEvent)
    _impl->listen();
  notifyPropertyChanged("page");
}

const std::string &PhChatTriggerNode::title() const { return _impl->title; }
void PhChatTriggerNode::setTitle(const std::string &title) {
  if (_impl->title == title)
    return;
  _impl->title = title;
  if (_impl->listener)
    _impl->listener->setPage(_impl->html());
  notifyPropertyChanged("title");
}

const std::string &PhChatTriggerNode::greeting() const {
  return _impl->greeting;
}
void PhChatTriggerNode::setGreeting(const std::string &greeting) {
  if (_impl->greeting == greeting)
    return;
  _impl->greeting = greeting;
  if (_impl->listener)
    _impl->listener->setPage(_impl->html());
  notifyPropertyChanged("greeting");
}

std::string PhChatTriggerNode::ask(const std::string &message,
                                   const std::string &session) {
  const std::string id = newId();
  auto reply = std::make_shared<PhHttpPendingReply>();
  _impl->answers[id] = reply;
  _impl->answerOrder.push_back(id);
  while (_impl->answerOrder.size() > kAnswersKept) {
    _impl->answers.erase(_impl->answerOrder.front());
    _impl->answerOrder.pop_front();
  }
  if (!_impl->started)
    refuse(*reply, 503, "Not playing: play the workflow to chat with it.");
  else
    _impl->arrived.push_back({message, session, std::move(reply)});
  return id;
}

PhVariant PhChatTriggerNode::answerOf(const std::string &id) const {
  auto result = std::make_shared<std::map<std::string, PhVariant>>();
  const auto found = _impl->answers.find(id);
  const auto answered =
      found != _impl->answers.end() ? found->second->answered() : std::nullopt;
  if (found == _impl->answers.end()) {
    (*result)["state"] = PhVariant(std::string("failed"));
    (*result)["error"] = PhVariant(std::string("Not asked here, or long ago."));
  } else if (!answered) {
    (*result)["state"] = PhVariant(
        std::string(found->second->isClosed() ? "failed" : "waiting"));
  } else {
    const auto json = nlohmann::json::parse(answered->body, nullptr, false);
    const bool ok = answered->status < 300 && json.contains("answer");
    (*result)["state"] = PhVariant(std::string(ok ? "answered" : "failed"));
    if (ok)
      (*result)["answer"] = PhVariant(json["answer"].get<std::string>());
    else
      (*result)["error"] =
          PhVariant(json.contains("error") && json["error"].is_string()
                        ? json["error"].get<std::string>()
                        : std::format("HTTP {}", answered->status));
  }
  return PhVariant(std::move(result));
}

void PhChatTriggerNode::onStart() {
  PhGraphNode::onStart();
  _impl->replySeen = findInput("reply")->revision();
  _impl->current = {};
  _impl->givesEvent = triggerRole() == TriggerRole::GivesEvent;
  _impl->started = true;
  if (!_impl->givesEvent)
    _impl->listen();
}

void PhChatTriggerNode::onStop() {
  _impl->started = false;
  _impl->letGo();
  for (auto &waiting : _impl->arrived)
    refuse(*waiting.reply, 503, "stopped");
  _impl->arrived.clear();
  _impl->current = {};
  _impl->listener.reset();
}

bool PhChatTriggerNode::needsGraphTick() const {
  return _impl->started && !_impl->givesEvent;
}

void PhChatTriggerNode::give(const PhVariant &event) {
  using Values = std::map<std::string, PhVariant>;
  const auto values = event.getAs<Values>();
  for (const char *name : {"message", "session"}) {
    const auto value = values ? values->find(name) : Values::const_iterator();
    findOutput(name)->setValue(values && value != values->end() ? value->second
                                                                : PhVariant());
  }
}

void PhChatTriggerNode::startRun(const PhVariant &event) {
  if (const auto graphRun = run())
    if (const auto handoff =
            std::dynamic_pointer_cast<ChatHandoff>(graphRun->handoff))
      _impl->current.reply = handoff->reply;
  give(event);
  trigger("received");
}

void PhChatTriggerNode::process() {
  if (_impl->listener)
    for (auto &taken : _impl->listener->take()) {
      const auto &fields = taken.submission.fields;
      const auto message = fields.find("message");
      if (message == fields.end() || message->second.empty()) {
        refuse(*taken.reply, 400, "Send {\"message\": \"...\"}.");
        continue;
      }
      const auto session = fields.find("session");
      _impl->arrived.push_back(
          {message->second,
           session != fields.end() && !session->second.empty() ? session->second
                                                               : newId(),
           std::move(taken.reply)});
    }
  if (const auto resource = _impl->page.shared()) {
    const PhDiagnostic status = resource->getStatus();
    _impl->error =
        status.severity == PhSeverity::Error ? status.message : std::string();
  }

  const uint64_t pulse = findInput("reply")->revision();
  if (pulse != _impl->replySeen) {
    _impl->replySeen = pulse;
    if (_impl->current.reply)
      answer(*_impl->current.reply, phValueText(findInput("answer")->value()));
  }
  findOutput("error")->setValue(PhVariant(_impl->error));

  // Each message its own run; the last one's values stay on the outputs, for
  // the editor to offer as {{ }}.
  if (triggerRole() == TriggerRole::StartsRuns) {
    for (auto &asked : _impl->arrived) {
      const PhVariant event = eventOf(asked);
      give(event);
      if (startRunFor(event, std::make_shared<ChatHandoff>(asked.reply))
              .empty())
        refuse(*asked.reply, 503, "No workflows here.");
    }
    _impl->arrived.clear();
    return;
  }

  // One at a time; a message waiting for its answer holds the next back.
  const bool answered =
      !_impl->current.reply || !_impl->current.reply->isOpen();
  if (answered && !_impl->arrived.empty()) {
    _impl->current = std::move(_impl->arrived.front());
    _impl->arrived.pop_front();
    give(eventOf(_impl->current));
    trigger("received");
  }
}

PH_REGISTRATION {
  PhType<PhChatTriggerNode>("ChatTriggerNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta(PhMeta::StartsRuns, true)
      .type_meta("label", std::string("Chat Trigger"))
      .type_meta(PhMeta::Description,
                 "Fires for each message of a chat -- at a Web Page, in the "
                 "editor's Chat panel, or from a program -- with its session "
                 "for Conversation Memory. The sender waits for reply with "
                 "answer. In a workflow each message is a run of its own.")
      .property("page", &PhChatTriggerNode::page, &PhChatTriggerNode::setPage)
      .meta(PhMeta::Description,
            "The Web Page asset to serve the chat at; only the editor and "
            "programs talk to it when empty.")
      .property("title", &PhChatTriggerNode::title,
                &PhChatTriggerNode::setTitle)
      .meta(PhMeta::Description, "What the chat page is called.")
      .property("greeting", &PhChatTriggerNode::greeting,
                &PhChatTriggerNode::setGreeting)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "What the page says first, before anyone writes.")
      .method("ask", &PhChatTriggerNode::ask)
      .params({"message", "session"})
      .meta(PhMeta::Description,
            "Says message in session, as at the page: an id for answerOf.")
      .method("answerOf", &PhChatTriggerNode::answerOf)
      .params({"id"})
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "How a message asked is going: {state (waiting, answered, "
            "failed), answer, error}.");
}
