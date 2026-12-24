#include "PhBrowserNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphRun.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/run/PhGraphDefinition.hpp>
#include <reflection/PhReflection.hpp>
#include "PhWebBrowserResource.hpp"

#include <chrono>
#include <map>
#include <utility>

namespace {

using Values = std::map<std::string, PhVariant>;

PhVariant valueOf(const std::string &json) {
  return json.empty() ? PhVariant()
                      : phValueFromJson(json).value_or(PhVariant());
}

} // namespace

// ── A page ──────────────────────────────────────────────────────────────────

PhBrowserNode::~PhBrowserNode() {
  if (_held)
    _held->disable();
}

PhRef<PhWebBrowserResource> PhBrowserNode::page() const { return _page; }
void PhBrowserNode::setPage(PhRef<PhWebBrowserResource> page) {
  if (_page.shared() == page.shared())
    return;
  _page = page.shared();
  if (_runs)
    hold(_page.shared());
  notifyPropertyChanged("page");
}

void PhBrowserNode::hold(std::shared_ptr<PhWebBrowserResource> page) {
  if (_held == page)
    return;
  if (page)
    page->enable();
  if (const auto before = std::exchange(_held, std::move(page)))
    before->disable();
  pageChanged();
}

void PhBrowserNode::onStart() {
  PhGraphNode::onStart();
  _runs = true;
  hold(_page.shared());
}

void PhBrowserNode::onStop() {
  _runs = false;
  hold(nullptr);
  PhGraphNode::onStop();
}

// ── Scripts ─────────────────────────────────────────────────────────────────

PhBrowserScriptNode::PhBrowserScriptNode() {
  setName("Run in Web Browser");
  // Every frame: a trigger is taken with its own frame's value, even while an
  // answer is waited for.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("run");
  addInput("value");
  addOutput("result", "any");
  addOutput("error", "string");
  addOutput("waiting", "number");
  addExecOutput("done");
  addExecOutput("failed");
}

void PhBrowserScriptNode::setCode(const std::string &code) {
  if (_code == code)
    return;
  _code = code;
  notifyPropertyChanged("code");
}

void PhBrowserScriptNode::onStart() {
  PhBrowserNode::onStart();
  _waiting.clear();
  _seen = findInput("run")->revision();
  findOutput("error")->setValue(PhVariant(std::string()));
}

void PhBrowserScriptNode::onStop() {
  _waiting.clear();
  PhBrowserNode::onStop();
}

void PhBrowserScriptNode::process() {
  if (const uint64_t pulse = findInput("run")->revision(); pulse != _seen) {
    _seen = pulse;
    const PhVariant value = findInput("value")->value();
    const auto page = held() ? held()->page() : nullptr;
    if (page) {
      _waiting.push_back(
          page->run(_code, value.isValid() ? phValueJson(value) : ""));
    } else {
      std::promise<PhBrowserAnswer> none;
      none.set_value({false, "No page: choose a Web Browser asset."});
      _waiting.push_back(none.get_future());
    }
  }

  // One a step, so that every answer is there with its own pulse.
  const char *fired = nullptr;
  if (!_waiting.empty() && _waiting.front().wait_for(std::chrono::seconds(0)) ==
                               std::future_status::ready) {
    PhBrowserAnswer answer;
    try {
      answer = _waiting.front().get();
    } catch (const std::future_error &) {
      answer.text = "The page was closed before it was done.";
    }
    _waiting.pop_front();
    findOutput("result")->setValue(answer.ok ? valueOf(answer.text)
                                             : PhVariant());
    findOutput("error")->setValue(
        PhVariant(answer.ok ? std::string() : answer.text));
    fired = answer.ok ? "done" : "failed";
  }
  findOutput("waiting")->setValue(
      PhVariant(static_cast<int64_t>(_waiting.size())));
  if (fired)
    trigger(fired);
}

// ── To the page ─────────────────────────────────────────────────────────────

PhBrowserSendNode::PhBrowserSendNode() {
  setName("Send to Web Browser");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("send");
  addInput("value");
}

void PhBrowserSendNode::setMessage(const std::string &name) {
  if (_message == name)
    return;
  _message = name;
  _any = false;
  notifyPropertyChanged("message");
}

void PhBrowserSendNode::setSendOnChange(bool send) {
  if (_sendOnChange == send)
    return;
  _sendOnChange = send;
  notifyPropertyChanged("sendOnChange");
}

void PhBrowserSendNode::setKeep(bool keep) {
  if (_keep == keep)
    return;
  _keep = keep;
  notifyPropertyChanged("keep");
}

void PhBrowserSendNode::onStart() {
  PhBrowserNode::onStart();
  _pulse = findInput("send")->revision();
  _to.reset();
  _any = false;
}

void PhBrowserSendNode::process() {
  const auto page = held() ? held()->page() : nullptr;
  if (!page || _message.empty())
    return;
  if (_to.lock() != page) {
    _to = page;
    _any = false;
  }
  const uint64_t pulse = findInput("send")->revision();
  const uint64_t change = findInput("value")->revision();
  const bool asked = std::exchange(_pulse, pulse) != pulse;
  const bool changed = std::exchange(_change, change) != change || !_any;
  if (!asked && !(_sendOnChange && changed))
    return;
  const PhVariant value = findInput("value")->value();
  std::string json = value.isValid() ? phValueJson(value) : std::string();
  // A pin that is given the same again each step has not changed; one that has
  // had nothing yet has nothing to say.
  if (!asked && (_any ? json == _sent : json.empty()))
    return;
  page->send(_message, json, _keep);
  _sent = std::move(json);
  _any = true;
}

// ── Messages ────────────────────────────────────────────────────────────────

PhBrowserMessageNode::PhBrowserMessageNode() {
  setName("Web Browser Message");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("name", "string");
  addOutput("value", "any");
  addOutput("waiting", "number");
  addExecOutput("received");
}

void PhBrowserMessageNode::setMessage(const std::string &name) {
  if (_message == name)
    return;
  _message = name;
  if (_listener)
    pageChanged();
  notifyPropertyChanged("message");
}

void PhBrowserMessageNode::setLatest(bool latest) {
  if (_latest == latest)
    return;
  _latest = latest;
  notifyPropertyChanged("latest");
}

void PhBrowserMessageNode::pageChanged() {
  _arrived.clear();
  _listener = held() ? held()->listen(_message) : nullptr;
}

void PhBrowserMessageNode::onStart() {
  // A run's own instance is given its message, and hears no other.
  if (triggerRole() == TriggerRole::GivesEvent)
    PhGraphNode::onStart();
  else
    PhBrowserNode::onStart();
}

void PhBrowserMessageNode::onStop() {
  PhBrowserNode::onStop();
  _arrived.clear();
}

void PhBrowserMessageNode::give(const PhVariant &event) {
  const auto values = event.getAs<Values>();
  for (const char *name : {"name", "value"}) {
    const auto value = values ? values->find(name) : Values::const_iterator();
    findOutput(name)->setValue(values && value != values->end() ? value->second
                                                                : PhVariant());
  }
}

void PhBrowserMessageNode::startRun(const PhVariant &event) {
  give(event);
  trigger("received");
}

void PhBrowserMessageNode::process() {
  if (_listener)
    for (auto &message : _listener->take())
      _arrived.push_back(std::move(message));

  const auto eventOf = [](const PhBrowserMessage &message) {
    auto event = std::make_shared<Values>();
    (*event)["name"] = PhVariant(message.name);
    (*event)["value"] = valueOf(message.value);
    return PhVariant(std::move(event));
  };
  bool received = false;
  if (triggerRole() == TriggerRole::StartsRuns) {
    for (const auto &message : std::exchange(_arrived, {})) {
      const PhVariant event = eventOf(message);
      give(event);
      startRunFor(event);
    }
  } else if (!_arrived.empty()) {
    if (_latest)
      _arrived.erase(_arrived.begin(), _arrived.end() - 1);
    give(eventOf(_arrived.front()));
    _arrived.pop_front();
    received = true;
  }
  findOutput("waiting")->setValue(
      PhVariant(static_cast<int64_t>(_arrived.size())));
  if (received)
    trigger("received");
}

PH_REGISTRATION {
  PhType<PhBrowserNode>("WebBrowserNode")
      .module("Browser")
      .base<PhGraphNode>()
      .property("page", &PhBrowserNode::page, &PhBrowserNode::setPage)
      .meta(PhMeta::Description,
            "The Web Browser asset. It is open for as long as the graph runs, "
            "whether anything shows it or not.");

  PhType<PhBrowserScriptNode>("WebBrowserScriptNode")
      .module("Browser")
      .constructor<>()
      .base<PhBrowserNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::Label, "Run in Web Browser")
      .typeMeta(PhMeta::Description,
                "Runs JavaScript in a web page when triggered, and gives what "
                "it comes to.")
      .property("code", &PhBrowserScriptNode::code,
                &PhBrowserScriptNode::setCode)
      .meta(PhMeta::Widget, "code")
      .meta(PhMeta::Description,
            "JavaScript. The input is there as value. An expression "
            "(document.title) is its own result; longer code says its own with "
            "return, and may use await.");

  PhType<PhBrowserSendNode>("WebBrowserSendNode")
      .module("Browser")
      .constructor<>()
      .base<PhBrowserNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::Label, "Send to Web Browser")
      .typeMeta(PhMeta::Description,
                "Tells a web page a value, which the page hears with "
                "phantom.on(\"name\", value => ...).")
      .property("message", &PhBrowserSendNode::message,
                &PhBrowserSendNode::setMessage)
      .meta(PhMeta::Description, "The name the page listens for.")
      .property("sendOnChange", &PhBrowserSendNode::sendOnChange,
                &PhBrowserSendNode::setSendOnChange)
      .meta(PhMeta::Description,
            "Send whenever the value changes, not only on a trigger.")
      .property("keep", &PhBrowserSendNode::keep, &PhBrowserSendNode::setKeep)
      .meta(PhMeta::Description,
            "For a value that holds until the next one, like a level: the page "
            "is told only the newest, and told it again when it is loaded "
            "again or goes on to another. Off is for what happens, like a hit: "
            "each is told once, and to nobody who comes later.");

  PhType<PhBrowserMessageNode>("WebBrowserMessageNode")
      .module("Browser")
      .constructor<>()
      .base<PhBrowserNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::StartsRuns)
      .typeMeta(PhMeta::Label, "Web Browser Message")
      .typeMeta(PhMeta::Description,
                "Fires for each message of a web page, which it sends with "
                "phantom.send(\"name\", value). In a OneShot Graph Scene each "
                "message is a run of its own.")
      .property("message", &PhBrowserMessageNode::message,
                &PhBrowserMessageNode::setMessage)
      .meta(PhMeta::Description,
            "Only messages of this name. Empty is every one.")
      .property("latest", &PhBrowserMessageNode::latest,
                &PhBrowserMessageNode::setLatest)
      .meta(PhMeta::Description,
            "Only the newest message each step, the older ones dropped: for "
            "a value that changes faster than the graph steps.");
}
