#include "resource/control/PhControlPanelResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhNumericValue.hpp"
#include "network/PhHttpAccess.hpp"
#include "network/PhHttpRouter.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhWebPage.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhVariablesPresetResource.hpp"
#include "resource/control/PhVariablesResource.hpp"
#include "settings/PhCredentialSettings.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>

#include <nlohmann/json.hpp>

namespace {

using json = nlohmann::json;
using Members = std::map<std::string, PhVariant>;

// Each holds one of the server's threads, which every route on the port
// shares, for as long as its page is open.
constexpr int kMostViewers = 12;
// How soon a page shows what was set elsewhere, and what removing the route
// waits for at most.
constexpr auto kPoll = std::chrono::milliseconds(40);
// A page whose machine is gone without a word is found out by writing to it.
constexpr auto kPing = std::chrono::seconds(10);
// What plays the Scene Flows; none in a tool without scenes.
std::atomic<PhPanelFlows *> flowsNow{nullptr};
constexpr size_t kMostKept = 1000;
constexpr size_t kMostSent = 256u << 10;

struct Settings {
  std::string address = "127.0.0.1";
  int port = 8108;
  std::string path = "/panel";
  std::string user;
  std::string credential;
  std::string tlsCertificate;
  std::string tlsKey;
};

std::string urlOf(const Settings &s) {
  const std::string host =
      s.address == "0.0.0.0" || s.address.empty() ? "localhost" : s.address;
  return std::format("{}://{}:{}{}",
                     s.tlsCertificate.empty() ? "http" : "https", host, s.port,
                     s.path);
}

std::string eventsPathOf(const std::string &path) {
  return path.back() == '/' ? path + "events" : path + "/events";
}

std::vector<std::string> linesOf(const std::string &text) {
  std::vector<std::string> lines;
  size_t start = 0;
  while (start <= text.size()) {
    const size_t end = std::min(text.find('\n', start), text.size());
    std::string line = text.substr(start, end - start);
    const size_t first = line.find_first_not_of(" \t\r");
    if (first != std::string::npos)
      lines.push_back(
          line.substr(first, line.find_last_not_of(" \t\r") - first + 1));
    start = end + 1;
  }
  return lines;
}

// A text that is not UTF-8 is no reason to show nothing.
std::string textOf(const json &value) {
  return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

// What suits a variable of this type; nothing when there is none.
PhPanelControlKind kindFor(const std::string &type, bool ranged) {
  using Kind = PhPanelControlKind;
  return type == "number"   ? (ranged ? Kind::Slider : Kind::Field)
         : type == "bool"   ? Kind::Toggle
         : type == "string" ? Kind::Field
         : type == "color"  ? Kind::Color
         : type == "vec2"   ? Kind::Pad
                            : Kind::Display;
}

bool suits(PhPanelControlKind kind, const std::string &type) {
  using Kind = PhPanelControlKind;
  switch (kind) {
  case Kind::Slider:
    return type == "number";
  case Kind::Field:
  case Kind::Choice:
    return type == "number" || type == "string";
  case Kind::Toggle:
    return type == "bool";
  case Kind::Color:
    return type == "color";
  case Kind::Pad:
    return type == "vec2";
  case Kind::Display:
    return true;
  default:
    return false;
  }
}

const char *nameOf(PhPanelControlKind kind) {
  switch (kind) {
  case PhPanelControlKind::Slider:
    return "slider";
  case PhPanelControlKind::Field:
    return "field";
  case PhPanelControlKind::Toggle:
    return "toggle";
  case PhPanelControlKind::Choice:
    return "choice";
  case PhPanelControlKind::Color:
    return "color";
  case PhPanelControlKind::Pad:
    return "pad";
  case PhPanelControlKind::Button:
    return "button";
  case PhPanelControlKind::Flow:
    return "flow";
  default:
    return "display";
  }
}

// A control with its variable looked up: what the page draws, and what one
// sent from there is held to.
struct Shown {
  PhPanelControlKind kind = PhPanelControlKind::Display;
  std::string name;
  std::string page;
  std::string description;
  std::shared_ptr<PhVariablesResource> variables;
  std::string variable;
  std::string type;
  double min = 0.0;
  double max = 1.0;
  std::vector<std::string> choices;
  std::shared_ptr<PhVariablesPresetResource> preset;
  double duration = 0.0;
  PhTweenEasing easing = PhTweenEasing::SmoothStep;
  std::string flow;
  std::optional<PhPanelFlows::Now> flowNow;

  json described() const {
    json control = {{"kind", nameOf(kind)}, {"name", name}, {"page", page}};
    if (!description.empty())
      control["description"] = description;
    if (kind == PhPanelControlKind::Slider || kind == PhPanelControlKind::Pad) {
      control["min"] = min;
      control["max"] = max;
    }
    if (kind == PhPanelControlKind::Choice)
      control["choices"] = choices;
    if (kind == PhPanelControlKind::Field)
      control["numeric"] = type == "number";
    if (kind == PhPanelControlKind::Flow) {
      control["states"] = json::array();
      if (flowNow)
        for (const auto &[id, name] : flowNow->states)
          control["states"].push_back({{"id", id}, {"name", name}});
    }
    return control;
  }

  json value() const {
    if (kind == PhPanelControlKind::Flow)
      return !flowNow ? json{{"playing", false}}
                      : json{{"playing", true},
                             {"on", flowNow->on},
                             {"next", flowNow->next},
                             {"seconds", std::floor(flowNow->seconds)},
                             {"held", flowNow->isHeld},
                             {"ready", flowNow->isReady},
                             {"led", flowNow->isLed},
                             {"problem", flowNow->problem}};
    if (!variables)
      return nullptr;
    const PhVariant now = variables->value(variable);
    if (kind == PhPanelControlKind::Display ||
        kind == PhPanelControlKind::Choice || type == "string")
      return phValueText(now);
    if (now.isBool())
      return now.toBool();
    const auto numbers = PhNumericValue::from(now);
    if (!numbers)
      return phValueText(now);
    return numbers->count() == 1 ? json(numbers->numbers[0])
                                 : json(numbers->numbers);
  }

  // Sets the variable to what the page sent. Throws std::invalid_argument
  // when that is nothing the control could say.
  void take(const json &sent) const;
  // Likewise of a Scene Flow: {"go": id}, {"prepare": id}, {"take": true} or
  // {"letGo": true}.
  void askFlow(const json &sent) const;
};

double limited(const json &sent, double min, double max) {
  if (!sent.is_number())
    throw std::invalid_argument("It takes a number.");
  const double number = sent.get<double>();
  return std::clamp(number, std::min(min, max), std::max(min, max));
}

void Shown::take(const json &sent) const {
  if (!variables || kind == PhPanelControlKind::Display)
    throw std::invalid_argument("It only shows something.");
  const auto list = [](std::vector<double> numbers) {
    auto made = std::make_shared<std::vector<PhVariant>>();
    for (const double number : numbers)
      made->emplace_back(number);
    return PhVariant(std::move(made));
  };
  PhVariant value;
  switch (kind) {
  case PhPanelControlKind::Slider:
    value = PhVariant(limited(sent, min, max));
    break;
  case PhPanelControlKind::Pad:
    if (!sent.is_array() || sent.size() != 2)
      throw std::invalid_argument("It takes two numbers.");
    value = list({limited(sent[0], min, max), limited(sent[1], min, max)});
    break;
  case PhPanelControlKind::Color:
    if (!sent.is_array() || (sent.size() != 3 && sent.size() != 4))
      throw std::invalid_argument("It takes the numbers of a colour.");
    {
      std::vector<double> numbers;
      for (const json &each : sent)
        numbers.push_back(limited(each, 0.0, 1.0));
      value = list(std::move(numbers));
    }
    break;
  case PhPanelControlKind::Toggle:
    if (!sent.is_boolean())
      throw std::invalid_argument("It is on or off.");
    value = PhVariant(sent.get<bool>());
    break;
  case PhPanelControlKind::Choice:
    if (!sent.is_string() ||
        std::ranges::find(choices, sent.get<std::string>()) == choices.end())
      throw std::invalid_argument("It is none of the choices.");
    value = PhVariant(sent.get<std::string>());
    if (type == "number")
      value = phValueFromJson(sent.get<std::string>()).value_or(value);
    break;
  default:
    if (type == "number") {
      if (!sent.is_number())
        throw std::invalid_argument("It takes a number.");
      value = PhVariant(sent.get<double>());
    } else {
      if (!sent.is_string())
        throw std::invalid_argument("It takes a text.");
      value = PhVariant(sent.get<std::string>());
    }
  }
  variables->setValue(variable, value);
}

void Shown::askFlow(const json &sent) const {
  using Ask = PhPanelFlows::Ask;
  if (!sent.is_object() || sent.size() != 1)
    throw std::invalid_argument("It takes one thing to do.");
  const std::string what = sent.begin().key();
  const json &given = sent.begin().value();
  const bool isState = what == "go" || what == "prepare";
  if (isState ? !given.is_string() || given.get<std::string>().empty()
              : given != true || (what != "take" && what != "letGo"))
    throw std::invalid_argument("It goes to a state, makes one ready, takes it "
                                "or lets go of it.");
  const Ask ask = what == "go"        ? Ask::GoTo
                  : what == "prepare" ? Ask::Prepare
                  : what == "take"    ? Ask::Take
                                      : Ask::LetGo;
  PhPanelFlows *flows = flowsNow;
  if (!flowNow || !flows)
    throw std::invalid_argument("It does not play.");
  if (flowNow->isLed)
    throw std::invalid_argument("Another machine leads the show.");
  if (!flows->ask(flow, ask, isState ? given.get<std::string>() : ""))
    throw std::invalid_argument("There is no such state.");
}

} // namespace

std::string PhPanelControl::flowOptions() const {
  PhPanelFlows *flows = flowsNow;
  return flows ? flows->options() : std::string();
}

std::string PhPanelControl::variableOptions() const {
  return variables ? variables->variableOptions() : std::string();
}

bool PhPanelControl::operator==(const PhPanelControl &other) const {
  return name == other.name && kind == other.kind &&
         variables.get() == other.variables.get() &&
         variable == other.variable && choices == other.choices &&
         preset.get() == other.preset.get() && duration == other.duration &&
         easing == other.easing && flow == other.flow && page == other.page;
}

struct PhPanelListener::Inbox {
  std::mutex mutex;
  std::deque<std::string> pressed;
};

struct PhControlPanelResource::Impl {
  mutable std::mutex mutex; // all below but the atomics
  Settings settings;
  std::string title;
  PhRef<PhVariablesResource> variables;
  std::vector<PhPanelControl> controls;
  std::vector<std::shared_ptr<PhPanelListener::Inbox>> inboxes;
  std::string password; // of `credential`, while it serves

  // Rises with every edit of what it shows.
  std::atomic<uint64_t> edits{1};
  std::atomic<bool> accepting{false};
  std::atomic<int> viewers{0};
  std::mutex wakeMutex;
  std::condition_variable wake;

  Settings snapshot() const {
    std::lock_guard lock(mutex);
    return settings;
  }
  std::string titleNow() const {
    std::lock_guard lock(mutex);
    return title.empty() ? std::string("Control Panel") : title;
  }
  // Those listed, or one for each variable.
  std::vector<PhPanelControl> chosen() const {
    std::lock_guard lock(mutex);
    if (controls.empty())
      return filledFrom({}, variables.shared());
    std::vector<PhPanelControl> all = controls;
    for (PhPanelControl &control : all)
      if (!control.variables)
        control.variables = variables;
    return all;
  }
  static std::vector<PhPanelControl>
  filledFrom(std::vector<PhPanelControl> controls,
             const std::shared_ptr<PhVariablesResource> &variables) {
    if (variables)
      for (std::string &name : variables->names())
        if (std::ranges::none_of(controls, [&](const PhPanelControl &control) {
              return control.hasVariable() && control.variable == name &&
                     (!control.variables ||
                      control.variables.get() == variables.get());
            })) {
          PhPanelControl control;
          control.variables = variables;
          control.variable = std::move(name);
          controls.push_back(std::move(control));
        }
    return controls;
  }

  std::vector<Shown> shown() const;
  // The controls, and what says that they are these: a page that shows others
  // is told so rather than set something else than was meant.
  static json layoutOf(const std::string &title,
                       const std::vector<Shown> &controls) {
    json layout = {{"title", title}, {"controls", json::array()}};
    for (const Shown &control : controls)
      layout["controls"].push_back(control.described());
    layout["revision"] =
        std::format("{:x}", std::hash<std::string>()(textOf(layout)));
    return layout;
  }

  bool mayUse(const Settings &s, const PhHttpServer::Request &request,
              PhHttpServer::Reply &reply) const;
  void serve(const Settings &s, const PhHttpServer::Request &request,
             PhHttpServer::Reply &reply);
  void press(const Shown &button);
  void follow(const Settings &s, const PhHttpServer::Request &request,
              PhHttpServer::StreamWriter &write);

  void edited() {
    ++edits;
    wake.notify_all();
  }
};

std::vector<Shown> PhControlPanelResource::Impl::shown() const {
  std::vector<Shown> all;
  // The variables' own descriptions, read once for each asset.
  std::map<const PhVariablesResource *, std::map<std::string, Members>> known;
  for (const PhPanelControl &control : chosen()) {
    Shown one;
    one.name = control.name;
    one.page = control.page;
    if (control.isButton()) {
      one.kind = PhPanelControlKind::Button;
      one.preset = control.preset.shared();
      one.duration = control.duration;
      one.easing = control.easing;
      if (one.name.empty() && one.preset)
        one.name = one.preset->name();
      all.push_back(std::move(one));
      continue;
    }
    if (control.isFlow()) {
      one.kind = PhPanelControlKind::Flow;
      one.flow = control.flow;
      if (PhPanelFlows *flows = flowsNow)
        one.flowNow = flows->now(control.flow);
      if (one.name.empty())
        one.name = "Scenes";
      all.push_back(std::move(one));
      continue;
    }
    const auto variables = control.variables.shared();
    // One of nothing is not shown: there would be nothing to say about it.
    if (!variables || !variables->has(control.variable))
      continue;
    auto [found, added] = known.try_emplace(variables.get());
    if (added)
      if (const auto list =
              variables->parameters().getAs<std::vector<PhVariant>>())
        for (const PhVariant &each : *list)
          if (const auto members = each.getAs<Members>();
              members && members->contains("name"))
            found->second[members->at("name").toString()] = *members;
    const Members &about = found->second[control.variable];
    const auto text = [&](const char *key) {
      const auto it = about.find(key);
      return it != about.end() && it->second.isString() ? it->second.toString()
                                                        : std::string();
    };
    const bool ranged = about.contains("min") && about.contains("max");
    if (ranged) {
      one.min = about.at("min").toReal();
      one.max = about.at("max").toReal();
    }
    one.variables = variables;
    one.variable = control.variable;
    one.type = variables->typeOf(control.variable);
    one.description = text("description");
    if (one.name.empty())
      one.name = control.variable;
    one.choices = linesOf(control.choices);
    one.kind = suits(control.kind, one.type) ? control.kind
                                             : kindFor(one.type, ranged);
    all.push_back(std::move(one));
  }
  return all;
}

bool PhControlPanelResource::Impl::mayUse(const Settings &s,
                                          const PhHttpServer::Request &request,
                                          PhHttpServer::Reply &reply) const {
  std::string password;
  {
    std::lock_guard lock(mutex);
    password = this->password;
  }
  if (!accepting) {
    reply.set(503, R"({"error":"Not in use."})", "application/json");
    return false;
  }
  if (!phIsOwnRequest(request, password.empty())) {
    reply.set(403, R"({"error":"Not from here."})", "application/json");
    return false;
  }
  if (!phGivesPassword(request, s.user, password)) {
    phAskForPassword(reply);
    return false;
  }
  return true;
}

void PhControlPanelResource::Impl::press(const Shown &button) {
  {
    std::lock_guard lock(mutex);
    for (const auto &inbox : inboxes) {
      std::lock_guard inboxLock(inbox->mutex);
      inbox->pressed.push_back(button.name);
      while (inbox->pressed.size() > kMostKept)
        inbox->pressed.pop_front();
    }
  }
  if (button.preset)
    button.preset->goTo(button.duration, button.easing);
}

void PhControlPanelResource::Impl::serve(const Settings &s,
                                         const PhHttpServer::Request &request,
                                         PhHttpServer::Reply &reply) {
  if (!mayUse(s, request, reply))
    return;
  if (request.method == "GET") {
    reply.set(200, phControlPanelPageHtml(titleNow()),
              "text/html; charset=utf-8");
    reply.headers.emplace_back("Cache-Control", "no-store");
    // Not inside a page of another site, to be pressed there unseen.
    reply.headers.emplace_back("Content-Security-Policy",
                               "frame-ancestors 'self'");
    return;
  }
  const auto refuse = [&](int status, const std::string &why) {
    reply.set(status, textOf({{"error", why}}), "application/json");
  };
  // A form on another site cannot send this type without asking first.
  if (!request.header("Content-Type").starts_with("application/json")) {
    refuse(415, "Send JSON.");
    return;
  }
  const json sent = json::parse(request.body, nullptr, false);
  if (!sent.is_object() || !sent.contains("control") ||
      !sent["control"].is_number_unsigned()) {
    refuse(400, "Send {\"control\": number, \"value\": ...}.");
    return;
  }
  const std::vector<Shown> controls = shown();
  if (!sent.contains("revision") ||
      sent["revision"] != layoutOf(titleNow(), controls)["revision"]) {
    refuse(409, "The panel has changed.");
    return;
  }
  const size_t index = sent["control"].get<size_t>();
  if (index >= controls.size()) {
    refuse(400, "There is no such control.");
    return;
  }
  try {
    if (const Shown &control = controls[index];
        control.kind == PhPanelControlKind::Button)
      press(control);
    else if (control.kind == PhPanelControlKind::Flow)
      control.askFlow(sent.value("value", json()));
    else
      control.take(sent.value("value", json()));
  } catch (const std::invalid_argument &e) {
    refuse(400, e.what());
    return;
  }
  wake.notify_all();
  reply.set(200, "{}", "application/json");
}

void PhControlPanelResource::Impl::follow(const Settings &s,
                                          const PhHttpServer::Request &request,
                                          PhHttpServer::StreamWriter &write) {
  const auto send = [&](const char *event, const json &data) {
    const std::string text =
        std::format("event: {}\ndata: {}\n\n", event, textOf(data));
    return write(text.data(), text.size());
  };
  struct Viewer {
    std::atomic<int> &count;
    int number;
    explicit Viewer(std::atomic<int> &count) : count(count), number(++count) {}
    ~Viewer() { --count; }
  };
  if (PhHttpServer::Reply refusal; !mayUse(s, request, refusal)) {
    send("refused", "Reload the page.");
    return;
  }
  const Viewer viewer(viewers);
  if (viewer.number > kMostViewers) {
    send("refused", "Too many have this panel open.");
    return;
  }

  std::string revision;
  std::vector<json> values;
  uint64_t seenChanges = 0;
  uint64_t seenEdits = 0;
  bool moving = false;
  auto lastSent = std::chrono::steady_clock::now();
  while (accepting) {
    // Asked for before the values are read: what comes after is for the next
    // turn.
    const uint64_t changesNow = PhVariablesResource::changes();
    const uint64_t editsNow = edits;
    if (changesNow != seenChanges || editsNow != seenEdits || moving) {
      seenChanges = changesNow;
      seenEdits = editsNow;
      const std::vector<Shown> controls = shown();
      json layout = layoutOf(titleNow(), controls);
      if (layout["revision"] != revision) {
        revision = layout["revision"].get<std::string>();
        values.assign(controls.size(), json());
        if (!send("panel", layout))
          return;
      }
      // Nobody says when a flow goes on: it is looked at.
      moving = std::ranges::any_of(controls, [](const Shown &control) {
        return control.kind == PhPanelControlKind::Flow ||
               (control.variables &&
                control.variables->isFading(control.variable));
      });
      json changed = json::object();
      for (size_t i = 0; i < controls.size(); ++i)
        if (json value = controls[i].value(); value != values[i]) {
          values[i] = value;
          changed[std::to_string(i)] = std::move(value);
        }
      if (!changed.empty()) {
        if (!send("values", changed))
          return;
        lastSent = std::chrono::steady_clock::now();
      }
    }
    if (std::chrono::steady_clock::now() - lastSent > kPing) {
      if (!write(":\n\n", 3))
        return;
      lastSent = std::chrono::steady_clock::now();
    }
    if (!write(nullptr, 0))
      return;
    std::unique_lock lock(wakeMutex);
    wake.wait_for(lock, kPoll);
  }
}

namespace {

class PanelDriver final : public PhDeviceResource::Driver {
public:
  PanelDriver(std::shared_ptr<PhControlPanelResource::Impl> impl,
              PhHttpRouter::Route page, PhHttpRouter::Route events,
              std::string url)
      : _impl(std::move(impl)), _page(page), _events(events),
        _url(std::move(url)) {}

  ~PanelDriver() override {
    // Let go of before the routes go: removing one waits for them.
    _impl->accepting = false;
    _impl->wake.notify_all();
    PhHttpRouter::shared().remove(_events);
    PhHttpRouter::shared().remove(_page);
  }

  bool pump(std::chrono::milliseconds budget) override {
    // The server's threads do the work.
    std::this_thread::sleep_for(
        std::min(budget, std::chrono::milliseconds(100)));
    return true;
  }

  std::string describe() const override { return "Serving " + _url; }

private:
  std::shared_ptr<PhControlPanelResource::Impl> _impl;
  PhHttpRouter::Route _page;
  PhHttpRouter::Route _events;
  std::string _url;
};

} // namespace

PhPanelListener::PhPanelListener(
    std::shared_ptr<PhControlPanelResource::Impl> impl)
    : _impl(std::move(impl)), _inbox(std::make_shared<Inbox>()) {
  std::lock_guard lock(_impl->mutex);
  _impl->inboxes.push_back(_inbox);
}

PhPanelListener::~PhPanelListener() {
  std::lock_guard lock(_impl->mutex);
  std::erase(_impl->inboxes, _inbox);
}

std::vector<std::string> PhPanelListener::take() {
  std::lock_guard lock(_inbox->mutex);
  std::vector<std::string> taken(
      std::make_move_iterator(_inbox->pressed.begin()),
      std::make_move_iterator(_inbox->pressed.end()));
  _inbox->pressed.clear();
  return taken;
}

PhControlPanelResource::PhControlPanelResource()
    : _impl(std::make_shared<Impl>()) {}

PhControlPanelResource::~PhControlPanelResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhControlPanelResource::openDriver(std::string &why) {
  const auto s = std::make_shared<const Settings>(_impl->snapshot());
  if (s->path.empty() || s->path.front() != '/') {
    statusReporter().info("Give its path, from /.");
    return nullptr;
  }
  std::string password;
  if (!s->credential.empty()) {
    const auto secret = phSecret(s->credential);
    if (!secret || secret->empty()) {
      why = phNoSecretMessage(s->credential);
      return nullptr;
    }
    password = *secret;
  } else if (!PhIpAddress::isLoopbackHost(s->address)) {
    why = "Reachable from other machines with no password: name one "
          "(credential), or listen on 127.0.0.1.";
    return nullptr;
  }
  const auto address = PhIpAddress::fromString(s->address);
  if (!address) {
    why = std::format("'{}' is not an address to listen on.", s->address);
    return nullptr;
  }
  PhHttpRouter::Tls tls;
  if (!s->tlsCertificate.empty()) {
    tls.certPath = PhFilePath::resolveString(s->tlsCertificate);
    tls.keyPath = PhFilePath::resolveString(s->tlsKey);
  }
  {
    std::lock_guard lock(_impl->mutex);
    _impl->password = std::move(password);
  }
  const PhEndpoint endpoint(*address, static_cast<uint16_t>(s->port));
  _impl->accepting = true;
  auto &router = PhHttpRouter::shared();
  const auto page = router.add(
      endpoint, s->path, {"GET", "POST"},
      [impl = _impl, s](const PhHttpServer::Request &request,
                        PhHttpServer::Reply &reply) {
        impl->serve(*s, request, reply);
      },
      why, kMostSent, tls);
  const auto events =
      page == 0 ? 0
                : router.addStream(
                      endpoint, eventsPathOf(s->path), "text/event-stream",
                      [impl = _impl, s](const PhHttpServer::Request &request,
                                        PhHttpServer::StreamWriter &write) {
                        impl->follow(*s, request, write);
                      },
                      why, tls);
  if (events == 0) {
    _impl->accepting = false;
    if (page != 0)
      router.remove(page);
    return nullptr;
  }
  return std::make_unique<PanelDriver>(_impl, page, events, urlOf(*s));
}

std::chrono::milliseconds PhControlPanelResource::retryInterval() const {
  // A port another program holds is not let go of within the second.
  return std::chrono::seconds(3);
}

std::string PhControlPanelResource::url() const {
  return urlOf(_impl->snapshot());
}

int PhControlPanelResource::viewers() const {
  return std::min(_impl->viewers.load(), kMostViewers);
}

std::vector<PhPanelControl> PhControlPanelResource::filled() const {
  std::lock_guard lock(_impl->mutex);
  return Impl::filledFrom(_impl->controls, _impl->variables.shared());
}

void PhControlPanelResource::fill() { setControls(filled()); }

std::string PhControlPanelResource::buttonOptions() const {
  std::string options;
  std::vector<std::string> listed;
  for (const Shown &control : _impl->shown())
    if (control.kind == PhPanelControlKind::Button && !control.name.empty() &&
        std::ranges::find(listed, control.name) == listed.end()) {
      options += (options.empty() ? "" : "\n") + control.name;
      listed.push_back(control.name);
    }
  return options;
}

std::unique_ptr<PhPanelListener> PhControlPanelResource::listen() {
  return std::make_unique<PhPanelListener>(_impl);
}

void PhControlPanelResource::setFlows(PhPanelFlows *flows) { flowsNow = flows; }

std::string PhControlPanelResource::title() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->title;
}
void PhControlPanelResource::setTitle(const std::string &title) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->title == title)
      return;
    _impl->title = title;
  }
  _impl->edited();
  notifyPropertyChanged("title");
}

PhRef<PhVariablesResource> PhControlPanelResource::variables() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->variables;
}
void PhControlPanelResource::setVariables(
    PhRef<PhVariablesResource> variables) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->variables.get() == variables.get())
      return;
    _impl->variables = std::move(variables);
  }
  _impl->edited();
  notifyPropertyChanged("variables");
}

std::vector<PhPanelControl> PhControlPanelResource::controls() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->controls;
}
void PhControlPanelResource::setControls(
    const std::vector<PhPanelControl> &controls) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->controls == controls)
      return;
    _impl->controls = controls;
  }
  _impl->edited();
  notifyPropertyChanged("controls");
}

// A setting the routes are served with: changing it serves them again.
#define PH_PANEL_SETTING(Type, Arg, Get, Set, field, name)                     \
  Type PhControlPanelResource::Get() const {                                   \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhControlPanelResource::Set(Arg value) {                                \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->settings.field == value)                                      \
        return;                                                                \
      _impl->settings.field = value;                                           \
    }                                                                          \
    restartDriver();                                                           \
    notifyPropertyChanged(name);                                               \
  }

#define PH_PANEL_TEXT(Get, Set, field, name)                                   \
  PH_PANEL_SETTING(std::string, const std::string &, Get, Set, field, name)

PH_PANEL_TEXT(address, setAddress, address, "address")
PH_PANEL_SETTING(int, int, port, setPort, port, "port")
PH_PANEL_TEXT(path, setPath, path, "path")
PH_PANEL_TEXT(user, setUser, user, "user")
PH_PANEL_TEXT(credential, setCredential, credential, "credential")
PH_PANEL_TEXT(tlsCertificate, setTlsCertificate, tlsCertificate,
              "tlsCertificate")
PH_PANEL_TEXT(tlsKey, setTlsKey, tlsKey, "tlsKey")

#undef PH_PANEL_TEXT
#undef PH_PANEL_SETTING

PH_REGISTRATION {
  using Kind = PhPanelControlKind;
  PhEnum<Kind>("PanelControlKind")
      .module("Resource")
      .value("Auto", Kind::Auto)
      .value("Slider", Kind::Slider)
      .value("Field", Kind::Field)
      .value("Toggle", Kind::Toggle)
      .value("Choice", Kind::Choice)
      .value("Color", Kind::Color)
      .value("Pad", Kind::Pad)
      .value("Display", Kind::Display)
      .value("Button", Kind::Button)
      .value("Flow", Kind::Flow);

  using C = PhPanelControl;
  PhType<C>("PanelControl")
      .module("Resource")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "One control of a Control Panel: for a variable, a button, or "
                "the states of a Scene Flow.")
      .property("name", &C::name)
      .meta(PhMeta::Description,
            "What it says; the variable's or the preset's name when empty.")
      .property("kind", &C::kind)
      .meta(PhMeta::Description,
            "Auto is what suits the variable: a slider for a number with a "
            "range, a pad for two numbers. So is one that does not suit it. "
            "Flow has the states of a Scene Flow, to go to or to make ready "
            "and take.")
      .property("variables", &C::variables)
      .meta(PhMeta::EditorVisibleWhen, "hasVariable")
      .meta(PhMeta::Description,
            "The Variables asset its variable is in; the panel's when none.")
      .property("variable", &C::variable)
      .meta(PhMeta::EditorVisibleWhen, "hasVariable")
      .meta(PhMeta::OptionsMethod, "variableOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description, "The variable it shows and sets.")
      .property("choices", &C::choices)
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Choice)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description, "What there is to choose from, one per line.")
      .property("preset", &C::preset)
      .meta(PhMeta::EditorVisibleWhen, "isButton")
      .meta(PhMeta::Description,
            "The Variables Preset it goes to. None for one that a graph "
            "listens to.")
      .property("duration", &C::duration)
      .meta(PhMeta::EditorVisibleWhen, "isButton")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How long it takes to get to the preset.")
      .property("easing", &C::easing)
      .meta(PhMeta::EditorVisibleWhen, "isButton")
      .property("flow", &C::flow)
      .meta(PhMeta::EditorVisibleWhen, "isFlow")
      .meta(PhMeta::OptionsMethod, "flowOptions")
      .meta(PhMeta::Description,
            "The Scene Flow, by the id of its asset; empty for the one that "
            "plays.")
      .property("page", &C::page)
      .meta(PhMeta::Description,
            "The tab it is on, by its name. There are tabs once there are two "
            "names.")
      .readOnlyProperty("isButton", &C::isButton)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("isFlow", &C::isFlow)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("hasVariable", &C::hasVariable)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .method("variableOptions", &C::variableOptions)
      .meta(PhMeta::ReadOnly)
      .method("flowOptions", &C::flowOptions)
      .meta(PhMeta::ReadOnly);

  using R = PhControlPanelResource;
  PhType<R>("ControlPanelResource")
      .module("Resource")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Control")
      .typeMeta(PhMeta::AssetIcon, "adjustments")
      .typeMeta(PhMeta::Label, "Control Panel")
      .typeMeta(PhMeta::Description,
                "Sliders, buttons and colours to work a show with, as a page "
                "for a browser, a tablet or a phone. They set the variables "
                "of a Variables asset; buttons go to presets, or start what a "
                "graph does with them; the states of a Scene Flow are there "
                "to go to. Served while a graph with a Control "
                "Panel node plays.")
      .property("title", &R::title, &R::setTitle)
      .meta(PhMeta::Description, "What the page is called.")
      .property("variables", &R::variables, &R::setVariables)
      .meta(PhMeta::Description,
            "The Variables asset of the controls that say no other. With no "
            "controls listed there is one for each of its variables.")
      .property("controls", &R::controls, &R::setControls)
      .meta(PhMeta::Widget, "records")
      .meta(PhMeta::Description, "In the order they are on the page.")
      .property("address", &R::address, &R::setAddress)
      .meta(PhMeta::Description,
            "Where to listen: 127.0.0.1 is this machine only; 0.0.0.0 every "
            "network, for a tablet, which needs a password (credential).")
      .property("port", &R::port, &R::setPort)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "Shared with the Web Pages and Webhook Receivers on the same "
            "address.")
      .property("path", &R::path, &R::setPath)
      .meta(PhMeta::Description, "The page's path, from /.")
      .property("user", &R::user, &R::setUser)
      .meta(PhMeta::Description,
            "The user name the password goes with; any when empty.")
      .property("credential", &R::credential, &R::setCredential)
      .meta(PhMeta::Description,
            "The name of the secret that is the page's password (HTTP "
            "Basic), from this machine's settings or the launch; none "
            "asked for when empty.")
      .property("tlsCertificate", &R::tlsCertificate, &R::setTlsCertificate)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::Description,
            "A PEM certificate to serve it over HTTPS, with tlsKey.")
      .property("tlsKey", &R::tlsKey, &R::setTlsKey)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::Description, "The certificate's PEM private key.")
      .readOnlyProperty("url", &R::url)
      .meta(PhMeta::Description, "Where to open it on this machine.")
      .readOnlyProperty("viewers", &R::viewers)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How many have it open.")
      .method("fill", &R::fill)
      .meta(PhMeta::AssetAction, "Add All Variables")
      .meta(PhMeta::Description,
            "Add a control for each variable of `variables` that has none.")
      .method("buttonOptions", &R::buttonOptions)
      .meta(PhMeta::ReadOnly);
}
