#include "PhHomeAssistantNodes.hpp"

#include <core/PhString.hpp>
#include <graph/PhGraphMeta.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphRun.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/run/PhGraphDefinition.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <map>
#include <span>
#include <utility>

namespace {

constexpr const char *kNoHome = "No home: choose a Home Assistant asset.";
// What a run is given of its event, by the names of the outputs.
constexpr const char *kStateOutputs[] = {"value", "text", "attributes"};
constexpr const char *kEventOutputs[] = {"type", "data"};
using Values = std::map<std::string, PhVariant>;

PhVariant valuesOf(PhGraphNode &node, std::span<const char *const> outputs) {
  auto values = std::make_shared<Values>();
  for (const char *name : outputs)
    (*values)[name] = node.findOutput(name)->value();
  return PhVariant(std::move(values));
}
// Nothing, for an event that has none.
void giveValues(PhGraphNode &node, std::span<const char *const> outputs,
                const PhVariant &event) {
  const auto values = event.getAs<Values>();
  for (const char *name : outputs) {
    const auto value = values ? values->find(name) : Values::const_iterator();
    node.findOutput(name)->setValue(
        values && value != values->end() ? value->second : PhVariant());
  }
}

} // namespace

// ── State ──────────────────────────────────────────────────────────────────

PhHomeAssistantStateNode::PhHomeAssistantStateNode() {
  setName("Home Assistant State");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("value", "any");
  addOutput("text", "string");
  addOutput("attributes", "json");
  addOutput("available", "bool");
  addOutput("error", "string");
  addExecOutput("changed");
}

PhHomeAssistantStateNode::~PhHomeAssistantStateNode() = default;

PhRef<PhHomeAssistantResource> PhHomeAssistantStateNode::home() const {
  return _home;
}
void PhHomeAssistantStateNode::setHome(PhRef<PhHomeAssistantResource> home) {
  if (_home.shared() == home.shared())
    return;
  _home = home.shared();
  listenAgain();
  notifyPropertyChanged("home");
}

void PhHomeAssistantStateNode::setEntity(const std::string &entity) {
  if (_entity == entity)
    return;
  _entity = entity;
  listenAgain();
  notifyPropertyChanged("entity");
}

void PhHomeAssistantStateNode::setAttribute(const std::string &attribute) {
  if (_attribute == attribute)
    return;
  _attribute = attribute;
  listenAgain();
  notifyPropertyChanged("attribute");
}

std::string PhHomeAssistantStateNode::entityOptions() const {
  const auto home = _home.shared();
  return home ? home->entityOptions() : std::string();
}
std::string PhHomeAssistantStateNode::attributeOptions() const {
  const auto home = _home.shared();
  return home ? home->attributeOptions(_entity) : std::string();
}

void PhHomeAssistantStateNode::listenAgain() {
  _arrived.clear();
  _known.reset();
  _isThere = false;
  _wasBlank = false;
  _listener.reset();
  const auto home = _home.shared();
  if (_listens && home && !PhString::trim(_entity).empty())
    _listener = home->listen(_entity);
}

void PhHomeAssistantStateNode::onStart() {
  PhGraphNode::onStart();
  _listens = triggerRole() != TriggerRole::GivesEvent;
  if (!_listens)
    return;
  // What it was the last time is not now.
  giveValues(*this, kStateOutputs, PhVariant());
  listenAgain();
}

void PhHomeAssistantStateNode::onStop() {
  _listens = false;
  listenAgain();
}

void PhHomeAssistantStateNode::startRun(const PhVariant &event) {
  giveValues(*this, kStateOutputs, event);
  findOutput("available")->setValue(PhVariant(true));
  trigger("changed");
}

// Brings the outputs up to date. Whether what is followed changed.
bool PhHomeAssistantStateNode::take(const PhHomeAssistantNews &news) {
  if (!news.state || !news.state->isAvailable()) {
    _isThere = false;
    _wasBlank = false;
    if (news.state)
      findOutput("text")->setValue(PhVariant(news.state->state));
    return false;
  }
  const PhArchive value = news.state->value(_attribute);
  const bool isBlank = value.isNull();
  // A button never pressed is "unknown", and its first press is one. What was
  // out of reach until now, and never known, may have been this all the time.
  const bool isChange = !isBlank && (_known ? *_known != value : _wasBlank);
  _isThere = !isBlank;
  _wasBlank = isBlank;
  if (!isBlank) {
    _known = value;
    findOutput("value")->setValue(value.toVariant());
  }
  findOutput("text")->setValue(PhVariant(news.state->state));
  findOutput("attributes")->setValue(news.state->attributes.toVariant());
  return isChange;
}

void PhHomeAssistantStateNode::process() {
  if (_listener)
    for (auto &news : _listener->take())
      _arrived.push_back(std::move(news));

  // Each change its own run, all at once; else one a step.
  const bool startsRuns = triggerRole() == TriggerRole::StartsRuns;
  bool isChanged = false;
  while (!_arrived.empty() && !isChanged) {
    const PhHomeAssistantNews news = std::move(_arrived.front());
    _arrived.pop_front();
    if (!take(news))
      continue;
    if (startsRuns)
      startRunFor(valuesOf(*this, kStateOutputs));
    else
      isChanged = true;
  }

  bool isThere = _isThere;
  std::string error;
  if (const auto home = _home.shared()) {
    isThere = isThere && home->isStreaming();
    error = PhString::trim(_entity).empty() ? "Choose the entity to follow."
                                            : home->entityError(_entity);
    if (const PhDiagnostic status = home->status();
        error.empty() && status.severity == PhSeverity::Error)
      error = status.message;
  } else {
    error = kNoHome;
  }
  findOutput("available")->setValue(PhVariant(isThere));
  findOutput("error")->setValue(PhVariant(error));
  if (isChanged)
    trigger("changed");
}

// ── Event ──────────────────────────────────────────────────────────────────

PhHomeAssistantEventNode::PhHomeAssistantEventNode() {
  setName("Home Assistant Event");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("type", "string");
  addOutput("data", "json");
  addOutput("error", "string");
  addExecOutput("fired");
}

PhHomeAssistantEventNode::~PhHomeAssistantEventNode() = default;

PhRef<PhHomeAssistantResource> PhHomeAssistantEventNode::home() const {
  return _home;
}
void PhHomeAssistantEventNode::setHome(PhRef<PhHomeAssistantResource> home) {
  if (_home.shared() == home.shared())
    return;
  _home = home.shared();
  listenAgain();
  notifyPropertyChanged("home");
}

void PhHomeAssistantEventNode::setEvent(const std::string &event) {
  if (_event == event)
    return;
  _event = event;
  listenAgain();
  notifyPropertyChanged("event");
}

void PhHomeAssistantEventNode::setMatch(const std::string &match) {
  if (_match == match)
    return;
  _match = match;
  _wanted = PhString::trim(match).empty() ? PhArchive::object()
                                          : PhArchive::fromJson(match);
  notifyPropertyChanged("match");
}

std::string PhHomeAssistantEventNode::eventOptions() const {
  const auto home = _home.shared();
  return home ? home->eventOptions() : std::string();
}

void PhHomeAssistantEventNode::listenAgain() {
  _arrived.clear();
  _listener.reset();
  const auto home = _home.shared();
  if (_listens && home && !PhString::trim(_event).empty())
    _listener = home->listenToEvent(_event);
}

void PhHomeAssistantEventNode::onStart() {
  PhGraphNode::onStart();
  _listens = triggerRole() != TriggerRole::GivesEvent;
  if (!_listens)
    return;
  giveValues(*this, kEventOutputs, PhVariant());
  listenAgain();
}

void PhHomeAssistantEventNode::onStop() {
  _listens = false;
  listenAgain();
}

void PhHomeAssistantEventNode::startRun(const PhVariant &event) {
  giveValues(*this, kEventOutputs, event);
  trigger("fired");
}

void PhHomeAssistantEventNode::process() {
  // Each its own run, all at once; else one a step.
  const bool startsRuns = triggerRole() == TriggerRole::StartsRuns;
  bool isFired = false;
  // What waits for its step stays with the listener, which keeps so many.
  if (_listener && _arrived.empty())
    for (auto &event : _listener->take())
      _arrived.push_back(std::move(event));
  while (!_arrived.empty() && !isFired) {
    const PhHomeAssistantEvent event = std::move(_arrived.front());
    _arrived.pop_front();
    if (!_wanted.isObject() || !phHomeAssistantMatches(event.data, _wanted))
      continue;
    findOutput("type")->setValue(PhVariant(event.type));
    findOutput("data")->setValue(event.data.toVariant());
    if (startsRuns)
      startRunFor(valuesOf(*this, kEventOutputs));
    else
      isFired = true;
  }

  std::string error;
  if (const auto home = _home.shared()) {
    error = PhString::trim(_event).empty() ? "Choose the event."
            : !_wanted.isObject()          ? "Match is no JSON object."
                                           : home->eventError(_event);
    if (const PhDiagnostic status = home->status();
        error.empty() && status.severity == PhSeverity::Error)
      error = status.message;
  } else {
    error = kNoHome;
  }
  findOutput("error")->setValue(PhVariant(error));
  if (isFired)
    trigger("fired");
}

// ── Action ─────────────────────────────────────────────────────────────────

struct PhHomeAssistantActionNode::Impl {
  PhRef<PhHomeAssistantResource> home;
  std::string action;
  std::string entity;
  std::string data;
  float timeout = 30.0f;

  // Taken in prepareJob() for the worker.
  std::shared_ptr<PhHomeAssistantResource> jobHome;
  PhHomeAssistantCall job;
  std::string jobError;
  std::chrono::milliseconds jobTimeout{};

  // The worker's.
  PhArchive resultResponse;
  std::string resultError;

  // Published.
  PhVariant response;
  std::string error;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhHomeAssistantActionNode::PhHomeAssistantActionNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Home Assistant Action");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("entity", "string");
  addInput("data", "json");
  addOutput("response", "json");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhHomeAssistantActionNode::~PhHomeAssistantActionNode() { onStop(); }

PhRef<PhHomeAssistantResource> PhHomeAssistantActionNode::home() const {
  return _impl->home.shared();
}
void PhHomeAssistantActionNode::setHome(PhRef<PhHomeAssistantResource> home) {
  if (_impl->home.shared() == home.shared())
    return;
  _impl->home = home.shared();
  notifyPropertyChanged("home");
}

const std::string &PhHomeAssistantActionNode::action() const {
  return _impl->action;
}
void PhHomeAssistantActionNode::setAction(const std::string &action) {
  if (_impl->action == action)
    return;
  _impl->action = action;
  notifyPropertyChanged("action");
}

const std::string &PhHomeAssistantActionNode::entity() const {
  return _impl->entity;
}
void PhHomeAssistantActionNode::setEntity(const std::string &entity) {
  if (_impl->entity == entity)
    return;
  _impl->entity = entity;
  notifyPropertyChanged("entity");
}

const std::string &PhHomeAssistantActionNode::data() const {
  return _impl->data;
}
void PhHomeAssistantActionNode::setData(const std::string &data) {
  if (_impl->data == data)
    return;
  _impl->data = data;
  syncHoles({_impl->data});
  notifyPropertyChanged("data");
}

float PhHomeAssistantActionNode::timeout() const { return _impl->timeout; }
void PhHomeAssistantActionNode::setTimeout(float seconds) {
  seconds = std::clamp(seconds, 1.0f, 3600.0f);
  if (_impl->timeout == seconds)
    return;
  _impl->timeout = seconds;
  notifyPropertyChanged("timeout");
}

std::string PhHomeAssistantActionNode::actionOptions() const {
  const auto home = _impl->home.shared();
  return home ? home->actionOptions() : std::string();
}
std::string PhHomeAssistantActionNode::entityOptions() const {
  const auto home = _impl->home.shared();
  return home ? home->entityOptions(phHomeAssistantDomain(_impl->action))
              : std::string();
}

PhDiagnostic PhHomeAssistantActionNode::status() const {
  const auto home = _impl->home.shared();
  if (!home)
    return PhDiagnostic::info("Choose a Home Assistant asset.");
  if (_impl->action.empty())
    return PhDiagnostic::info("Choose the action.");
  return home->status();
}

void PhHomeAssistantActionNode::onAsyncReset() {
  _impl->response = PhVariant();
  _impl->error.clear();
}

bool PhHomeAssistantActionNode::prepareJob() {
  if (!detectTrigger(findInput("trigger")->value()))
    return false;
  _impl->jobHome = _impl->home.shared();
  _impl->jobError = _impl->jobHome ? "" : kNoHome;
  _impl->jobTimeout =
      std::chrono::milliseconds(static_cast<int64_t>(_impl->timeout * 1000.0f));
  const PhVariant entity = findInput("entity")->value();
  _impl->job.action = _impl->action;
  _impl->job.entities = phHomeAssistantEntities(
      entity.isString() && !entity.toString().empty() ? entity.toString()
                                                      : _impl->entity);
  if (const PhVariant data = findInput("data")->value(); phIsStructured(data)) {
    _impl->job.data = phValueToArchive(data);
  } else {
    const std::string text = filled(_impl->data, PhTextEncoding::Json);
    _impl->job.data = PhString::trim(text).empty() ? PhArchive::object()
                                                   : PhArchive::fromJson(text);
  }
  if (!_impl->job.data.isObject() && _impl->jobError.empty())
    _impl->jobError = "The data is no JSON object.";
  return true;
}

PhRequestOutcome PhHomeAssistantActionNode::runRequest() {
  _impl->resultResponse = PhArchive();
  _impl->resultError = _impl->jobError;
  if (!_impl->resultError.empty())
    return PhRequestOutcome::Failed;
  PhHomeAssistantAnswer answer =
      _impl->jobHome->call(_impl->job, _impl->jobTimeout, stopToken());
  _impl->resultResponse = std::move(answer.response);
  _impl->resultError = std::move(answer.error);
  switch (answer.is) {
  case PhHomeAssistantAnswer::Is::Done:
    return PhRequestOutcome::Done;
  case PhHomeAssistantAnswer::Is::NotSent:
    return PhRequestOutcome::TryAgain;
  default:
    // It may have been done: a toggle sent again would undo it.
    return PhRequestOutcome::Failed;
  }
}

void PhHomeAssistantActionNode::publishResult() {
  _impl->jobHome.reset();
  _impl->response = _impl->resultResponse.toVariant();
  _impl->error = _impl->resultError;
  if (_impl->error.empty())
    ++_impl->donePulse;
  else
    ++_impl->failedPulse;
}

void PhHomeAssistantActionNode::onProcessTick() {
  findOutput("response")->setValue(_impl->response);
  findOutput("error")->setValue(PhVariant(_impl->error));
  if (_impl->donePulse > 0)
    findOutput("done")->setValue(_impl->donePulse);
  if (_impl->failedPulse > 0)
    findOutput("failed")->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  using S = PhHomeAssistantStateNode;
  PhType<S>("HomeAssistantStateNode")
      .module("HomeAssistant")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::StartsRuns)
      .typeMeta(PhMeta::Label, "Home Assistant State")
      .typeMeta(PhMeta::Description,
                "What an entity of Home Assistant is -- a switch, a sensor, a "
                "media player -- and changed when it becomes another. In a "
                "OneShot Graph Scene each change is a run of its own.")
      .property("home", &S::home, &S::setHome)
      .meta(PhMeta::Description, "The Home Assistant asset.")
      .property("entity", &S::entity, &S::setEntity)
      .meta(PhMeta::OptionsMethod, "entityOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description, "What to follow: sensor.hall_temperature.")
      .property("attribute", &S::attribute, &S::setAttribute)
      .meta(PhMeta::OptionsMethod, "attributeOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "One of its attributes to follow in place of its state, such as "
            "volume_level of a media player. Empty for the state.")
      .method("entityOptions", &S::entityOptions)
      .meta(PhMeta::ReadOnly)
      .method("attributeOptions", &S::attributeOptions)
      .meta(PhMeta::ReadOnly);

  using E = PhHomeAssistantEventNode;
  PhType<E>("HomeAssistantEventNode")
      .module("HomeAssistant")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::StartsRuns)
      .typeMeta(PhMeta::Label, "Home Assistant Event")
      .typeMeta(PhMeta::Description,
                "Fires when something happens in a home that is no state: a "
                "remote's button, a doorbell, a tag held to a reader. In a "
                "OneShot Graph Scene each is a run of its own.")
      .property("home", &E::home, &E::setHome)
      .meta(PhMeta::Description, "The Home Assistant asset.")
      .property("event", &E::event, &E::setEvent)
      .meta(PhMeta::OptionsMethod, "eventOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "An entity that stands for an event (event.doorbell), or a type of "
            "event (tag_scanned), of which Home Assistant tells only an "
            "administrator.")
      .property("match", &E::match, &E::setMatch)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "Only those whose data has this, a JSON object: "
            "{\"event_type\": \"double_press\"}, {\"tag_id\": \"stage\"}. "
            "Empty for all.")
      .method("eventOptions", &E::eventOptions)
      .meta(PhMeta::ReadOnly);

  using A = PhHomeAssistantActionNode;
  PhType<A>("HomeAssistantActionNode")
      .module("HomeAssistant")
      .constructor<>()
      .base<PhRequestGraphNode>()
      .typeMeta(PhMeta::Category, "Network")
      .typeMeta(PhMeta::Label, "Home Assistant Action")
      .typeMeta(
          PhMeta::Description,
          "Has Home Assistant do something when triggered: switch.toggle, "
          "media_player.volume_set, a script. done fires once it is.")
      .property("home", &A::home, &A::setHome)
      .meta(PhMeta::Description, "The Home Assistant asset.")
      .property("action", &A::action, &A::setAction)
      .meta(PhMeta::OptionsMethod, "actionOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description, "What to do: switch.turn_on.")
      .property("entity", &A::entity, &A::setEntity)
      .meta(PhMeta::OptionsMethod, "entityOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "With what: switch.fan, or several separated by commas. The input "
            "of the same name takes its place. Empty for an action that needs "
            "none.")
      .property("data", &A::data, &A::setData)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::TextTemplate)
      .meta(PhMeta::Description,
            "What more to say, a JSON object: {\"volume_level\": {{volume}}}, "
            "where {{volume}} is an input of that name. An object on the data "
            "input takes its place.")
      .property("timeout", &A::timeout, &A::setTimeout)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 3600.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long to wait for it to be done. A script answers at its end.")
      .method("actionOptions", &A::actionOptions)
      .meta(PhMeta::ReadOnly)
      .method("entityOptions", &A::entityOptions)
      .meta(PhMeta::ReadOnly)
      .readOnlyProperty("status", &A::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Whether it can be called.");
}
