#include "PhPjLinkResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhLog.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhTcpSocket.hpp>
#include <network/PhWebhookSignature.hpp>
#include <reflection/PhReflection.hpp>
#include <settings/PhCredentialSettings.hpp>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <utility>

namespace {

using Clock = std::chrono::steady_clock;
using Milliseconds = std::chrono::milliseconds;
using namespace std::chrono_literals;

// A projector answers within 2 s, and a wrong password after 2 s more.
constexpr auto kPatience = 5s;
// How long whoever lets go of it waits for what it was told last.
constexpr auto kLastWords = 3s;
// While something is under way: asked again after so long.
constexpr auto kSoon = 2s;
// Told to go on or off, it may say for a while that it did not.
constexpr auto kSettling = 30s;

enum class Order { Power, Input, VideoMute, AudioMute, Freeze };

constexpr std::array<std::pair<Order, const char *>, 4> kSwitches = {{
    {Order::Power, "Power"},
    {Order::VideoMute, "Video Mute"},
    {Order::AudioMute, "Audio Mute"},
    {Order::Freeze, "Freeze"},
}};

const char *whatIs(Order order) {
  switch (order) {
  case Order::Power:
    return "be switched";
  case Order::Input:
    return "show that input";
  case Order::VideoMute:
    return "mute its picture";
  case Order::AudioMute:
    return "mute its sound";
  case Order::Freeze:
    return "freeze its picture";
  }
  return "";
}

std::string ownRandom() {
  std::random_device device;
  std::string text;
  for (int i = 0; i < 4; ++i)
    text += std::format("{:08x}", static_cast<uint32_t>(device()));
  return text;
}

} // namespace

struct PhPjLinkResource::Impl {
  struct Settings {
    std::string host;
    int port = PhPjLink::kPort;
    std::string credential;
    double pollInterval = 5.0;
    // Testing.
    std::optional<std::string> password;
    std::optional<Milliseconds> pace;

    Milliseconds poll() const {
      return pace ? *pace : Milliseconds(static_cast<int>(pollInterval * 1e3));
    }
    Milliseconds soon() const {
      return pace ? *pace : std::min(poll(), Milliseconds(kSoon));
    }
  };
  struct Wanted {
    std::string value;
    uint64_t serial = 0;  // tells it from a later one
    uint64_t session = 0; // the last it was offered in; 0 for not yet
  };

  mutable std::mutex mutex;
  std::condition_variable woken;
  Settings settings;
  PhPjLinkState state;
  std::map<Order, Wanted> wanted;
  std::deque<std::pair<std::string, std::string>> steps;
  uint64_t serial = 0;
  bool inUse = false;
  std::vector<std::shared_ptr<PhActuator>> switches;

  bool want(Order order, std::string value) {
    {
      std::lock_guard lock(mutex);
      if (!inUse)
        return false;
      wanted[order] = {std::move(value), ++serial, 0};
    }
    woken.notify_all();
    return true;
  }
  bool step(const char *name, bool up) {
    {
      std::lock_guard lock(mutex);
      if (!inUse || !state.isOnline || steps.size() >= 32)
        return false;
      steps.emplace_back(name, up ? "1" : "0");
    }
    woken.notify_all();
    return true;
  }
  bool hasNewsLocked() const {
    return !steps.empty() || std::ranges::any_of(wanted, [](const auto &each) {
      return each.second.session == 0;
    });
  }
};

namespace {

class Projector final : public PhDeviceResource::Driver {
public:
  using Impl = PhPjLinkResource::Impl;
  using Refuse = std::function<void(const std::string &)>;

  Projector(std::shared_ptr<Impl> impl, Impl::Settings settings,
            std::string password, PhStatus &status, Refuse refuse)
      : _impl(std::move(impl)), _settings(std::move(settings)),
        _password(std::move(password)), _status(status),
        _refuse(std::move(refuse)) {}

  ~Projector() override {
    // A show that ends switches its projectors off, and is closed.
    const auto until = Clock::now() + kLastWords;
    while (!_refused && Clock::now() < until && hasNews())
      pump(20ms);
    _socket.reset();
    _state = {};
    publish();
  }

  bool pump(Milliseconds budget) override {
    if (!std::exchange(_introduced, true))
      _status.info(std::format("Connecting to {}.", _settings.host));
    const auto until = Clock::now() + budget;
    do {
      switch (_step) {
      case Step::Idle:
        if (!waitForTurn(until))
          return true;
        begin();
        break;
      case Step::Connecting:
        if (_socket->waitWritable(left(until))) {
          if (_socket->finishConnect())
            go(Step::Greeting);
          else
            fail("nothing there takes PJLink connections");
        } else if (Clock::now() > _deadline) {
          fail("it does not answer");
        }
        break;
      default:
        if (const auto line = readLine(until))
          hear(*line);
        break;
      }
    } while (!_refused && Clock::now() < until);
    return !_refused;
  }

  std::string describe() const override {
    return std::format("{}:{}", _settings.host, _settings.port);
  }
  bool streams() const override { return _state.isOnline; }

private:
  enum class Step { Idle, Connecting, Greeting, Security, Answer };
  enum class Scheme { Unknown, Md5, Sha256 };

  struct Request {
    int cls = 1;
    std::string name;
    std::string value;
    std::optional<Order> order; // told, not asked
    uint64_t serial = 0;
  };

  static Milliseconds left(Clock::time_point until) {
    return std::max(Milliseconds(0), std::chrono::duration_cast<Milliseconds>(
                                         until - Clock::now()));
  }
  void go(Step step) {
    _step = step;
    _deadline = Clock::now() + kPatience;
  }

  bool hasNews() const {
    std::lock_guard lock(_impl->mutex);
    return _impl->hasNewsLocked() || (_request.order && _step != Step::Idle);
  }

  bool waitForTurn(Clock::time_point until) {
    std::unique_lock lock(_impl->mutex);
    _impl->woken.wait_until(lock, std::min(until, _next),
                            [this] { return _impl->hasNewsLocked(); });
    return _impl->hasNewsLocked() || Clock::now() >= _next;
  }

  // ── A connection ─────────────────────────────────────────────────────────

  void begin() {
    ++_session;
    _received.clear();
    _digest.clear();
    _request = {};
    _asked = false;
    PhIpAddress address;
    if (const auto literal = PhIpAddress::fromString(_settings.host)) {
      address = *literal;
    } else {
      const auto found = PhIpAddress::resolve(_settings.host);
      if (found.empty()) {
        fail("there is no such host");
        return;
      }
      address = found.front();
    }
    _socket = std::make_unique<PhTcpSocket>();
    if (!_socket->startConnect(
            PhEndpoint(address, static_cast<uint16_t>(_settings.port)))) {
      fail("it cannot be reached");
      return;
    }
    go(Step::Connecting);
  }

  std::optional<std::string> readLine(Clock::time_point until) {
    while (true) {
      if (const size_t end = _received.find('\r'); end != std::string::npos) {
        std::string line = _received.substr(0, end);
        _received.erase(0, end + 1);
        // Some end theirs with a line feed as well.
        if (const size_t begin = line.find_first_not_of('\n');
            begin != std::string::npos)
          return line.substr(begin);
        continue;
      }
      if (!_socket->waitReadable(left(std::min(until, _deadline)))) {
        if (Clock::now() >= _deadline)
          hearNothing("it does not answer");
        return std::nullopt;
      }
      std::array<char, 512> chunk;
      const long size = _socket->receive(chunk.data(), chunk.size());
      if (size > 0 && _received.size() < 4096) {
        _received.append(chunk.data(), static_cast<size_t>(size));
        continue;
      }
      if (size < 0 && _socket->lastError() == PhSocket::Error::WouldBlock)
        return std::nullopt;
      hearNothing("it hung up");
      return std::nullopt;
    }
  }

  void hearNothing(const char *why) {
    if (_step == Step::Security && _scheme == Scheme::Unknown) {
      useMd5();
      return;
    }
    // One that keeps silent about a question it does not know has answered the
    // others.
    if (_step == Step::Answer && !_request.order && _hasAnswered) {
      // While it warms up or cools down any may go unheard.
      if (!isUnderWay() && ++_silences[_request.name] >= 3)
        _unknown.insert(_request.name);
      finish();
      return;
    }
    fail(why);
  }

  // It is older than SHA-256: from the start again, as those have it.
  void useMd5() {
    _scheme = Scheme::Md5;
    begin();
  }

  void send(const std::string &line) {
    const std::string bytes = line + "\r";
    if (!_socket->sendAll(bytes.data(), bytes.size()))
      fail("it hung up");
  }

  void hear(const std::string &line) {
    using Kind = PhPjLink::Greeting::Kind;
    const auto greeting = PhPjLink::greeting(line);
    if (_step == Step::Security) {
      if (greeting && greeting->kind == Kind::Sha256) {
        _scheme = Scheme::Sha256;
        _digest =
            PhPjLink::digestSha256(greeting->random, ownRandom(), _password);
        start();
      } else {
        useMd5();
      }
      return;
    }
    if (greeting && greeting->kind == Kind::Refused) {
      refuse("It refused the password.");
      return;
    }
    if (_step == Step::Greeting) {
      if (!greeting) {
        fail("what answers there does not speak PJLink");
      } else if (greeting->kind == Kind::Open) {
        start();
      } else if (_password.empty()) {
        refuse("It wants a password: name it in Credential.");
      } else if (_scheme == Scheme::Md5) {
        _digest = PhPjLink::digestMd5(greeting->random, _password);
        start();
      } else {
        go(Step::Security);
        send(PhPjLink::kAskSha256);
      }
      return;
    }
    const auto answer = PhPjLink::answer(line);
    if (!answer || answer->name != _request.name)
      return; // to something that was given up on
    _hasAnswered = true;
    if (_request.order)
      heed(*answer);
    else
      learn(*answer);
    next();
  }

  // ── What is said on it ───────────────────────────────────────────────────

  void start() {
    _hasAnswered = false;
    _queue.clear();
    if (_class == 0)
      ask(1, "CLSS");
    ask(1, "POWR");
    for (const char *name : {"NAME", "INF1", "INF2"})
      if (!_told.contains(name))
        ask(1, name);
    next();
  }

  // The rest, which takes knowing its class.
  void askTheRest() {
    const int cls = std::max(1, _class);
    if (!_told.contains("INST"))
      ask(cls, "INST");
    ask(cls, "INPT");
    ask(1, "AVMT");
    if (cls >= 2)
      ask(2, "FREZ");
    ask(1, "ERST");
    ask(1, "LAMP");
  }

  void ask(int cls, const std::string &name, const std::string &what = {}) {
    if (!_unknown.contains(name))
      _queue.push_back({cls, name, "?" + what, std::nullopt, 0});
  }

  void next() {
    if (_step == Step::Idle)
      return; // it failed meanwhile
    if (_queue.empty() && !std::exchange(_asked, true))
      askTheRest();
    // Told before it is asked, so that the answers are those of after; but
    // what it takes to tell it comes first.
    if (_class != 0 || _queue.empty() || _queue.front().name != "CLSS") {
      if (auto order = takeOrder()) {
        say(std::move(*order));
        return;
      }
    }
    if (_queue.empty()) {
      finish();
      return;
    }
    Request request = std::move(_queue.front());
    _queue.pop_front();
    say(std::move(request));
  }

  void say(Request request) {
    _request = std::move(request);
    go(Step::Answer);
    send(std::exchange(_digest, {}) +
         PhPjLink::command(_request.cls, _request.name, _request.value));
  }

  std::optional<Request> takeOrder() {
    std::lock_guard lock(_impl->mutex);
    const int cls = std::max(1, _class);
    for (auto it = _impl->wanted.begin(); it != _impl->wanted.end();) {
      const Order order = it->first;
      Impl::Wanted &wanted = it->second;
      if (wanted.session == _session) {
        ++it;
        continue;
      }
      wanted.session = _session;
      const auto told = [&](int c, const char *name, std::string value) {
        return Request{c, name, std::move(value), order, wanted.serial};
      };
      switch (order) {
      case Order::Power:
        return told(1, "POWR", wanted.value);
      case Order::VideoMute:
        return told(1, "AVMT", "1" + wanted.value);
      case Order::AudioMute:
        return told(1, "AVMT", "2" + wanted.value);
      case Order::Freeze:
        return told(2, "FREZ", wanted.value);
      case Order::Input: {
        const std::string code = _state.codeOf(wanted.value);
        if (!code.empty())
          return told(cls, "INPT", code);
        // Its names may not be known yet: it tells them once it is on.
        if (hasInputNames()) {
          _notice = std::format("It has no input '{}'.", wanted.value);
          it = _impl->wanted.erase(it);
          continue;
        }
        break;
      }
      }
      ++it;
    }
    if (_impl->steps.empty())
      return std::nullopt;
    auto [name, value] = std::move(_impl->steps.front());
    _impl->steps.pop_front();
    return Request{2, std::move(name), std::move(value), std::nullopt, 0};
  }

  bool hasInputNames() const {
    return _told.contains("INST") &&
           (_class < 2 ||
            std::ranges::none_of(
                _queue, [](const Request &r) { return r.name == "INNM"; }));
  }

  // The answer to what it was told.
  void heed(const PhPjLink::Answer &answer) {
    const Order order = *_request.order;
    const int error = answer.error();
    if (error == 3)
      return; // not now: offered again next time
    {
      std::lock_guard lock(_impl->mutex);
      // Not when it was told something else meanwhile.
      if (const auto it = _impl->wanted.find(order);
          it != _impl->wanted.end() && it->second.serial == _request.serial)
        _impl->wanted.erase(it);
    }
    if (error != 0) {
      _notice = error == 4 ? "It reports a failure."
                           : std::format("It cannot {}.", whatIs(order));
      PH_LOG_WARN("PJLink {}: {}", describe(), _notice);
      return;
    }
    _notice.clear();
    const bool on = _request.value.back() == '1';
    if (order == Order::Power)
      _settled = Clock::now() + kSettling;
    else if (order == Order::VideoMute)
      _state.videoMute = on;
    else if (order == Order::AudioMute)
      _state.audioMute = on;
    else if (order == Order::Freeze)
      _state.freeze = on;
    else
      _state.input = _request.value;
  }

  // The answer to what it was asked.
  void learn(const PhPjLink::Answer &answer) {
    const std::string &name = answer.name;
    const int error = answer.error();
    const std::string value = error == 0 ? answer.value : std::string();
    if (name == "SVOL" || name == "MVOL") {
      if (error != 0)
        _notice = "Its volume cannot be stepped now.";
      return;
    }
    if (error == 1)
      _unknown.insert(name);
    if (name == "CLSS") {
      _class = value.empty() ? 1 : std::clamp(std::atoi(value.c_str()), 1, 2);
    } else if (name == "POWR") {
      _state.power = value == "0"   ? PhPjLinkPower::Off
                     : value == "1" ? PhPjLinkPower::On
                     : value == "2" ? PhPjLinkPower::Cooling
                     : value == "3" ? PhPjLinkPower::WarmingUp
                                    : PhPjLinkPower::Unknown;
    } else if (name == "NAME" || name == "INF1" || name == "INF2") {
      (name == "NAME"   ? _state.name
       : name == "INF1" ? _state.maker
                        : _state.model) = value;
      if (error == 0)
        _told.insert(name);
    } else if (name == "INST") {
      if (error != 0)
        return;
      _told.insert(name);
      _state.inputs.clear();
      std::istringstream codes(value);
      for (std::string code; codes >> code;)
        if (!PhPjLink::inputName(code).empty()) {
          _state.inputs.push_back({code, {}});
          if (_class >= 2)
            ask(2, "INNM", code);
        }
    } else if (name == "INNM") {
      const std::string code = _request.value.substr(1);
      for (auto &input : _state.inputs)
        if (input.code == code)
          input.name = value;
    } else if (name == "INPT") {
      _state.input = value;
    } else if (name == "AVMT") {
      const bool known = value.size() == 2;
      const bool on = known && value[1] == '1';
      _state.videoMute =
          known ? std::optional(on && value[0] != '2') : std::nullopt;
      _state.audioMute =
          known ? std::optional(on && value[0] != '1') : std::nullopt;
    } else if (name == "FREZ") {
      _state.freeze =
          value.empty() ? std::nullopt : std::optional(value == "1");
    } else if (name == "ERST") {
      _state.complaints = value;
    } else if (name == "LAMP") {
      if (error == 3)
        return; // it has not fewer hours for that
      _state.lamps.clear();
      std::istringstream lamps(value);
      int hours = 0;
      int on = 0;
      while (lamps >> hours >> on)
        _state.lamps.push_back({hours, on != 0});
    }
  }

  // ── How it went ──────────────────────────────────────────────────────────

  void finish() {
    _socket.reset();
    _step = Step::Idle;
    _request = {};
    _trouble.clear();
    _state.isOnline = true;
    publish();

    bool waits = false;
    {
      std::lock_guard lock(_impl->mutex);
      waits = !_impl->wanted.empty();
    }
    _next = Clock::now() +
            (waits || isUnderWay() ? _settings.soon() : _settings.poll());

    std::string how = _state.power == PhPjLinkPower::On          ? "On"
                      : _state.power == PhPjLinkPower::Off       ? "Off"
                      : _state.power == PhPjLinkPower::Cooling   ? "Cooling"
                      : _state.power == PhPjLinkPower::WarmingUp ? "Warming up"
                                                                 : "There";
    if (!_state.input.empty())
      how += ", " + _state.labelOf(_state.input);
    if (waits)
      how += "; what it was told waits until it takes it";
    how += ".";
    bool isError = false;
    if (const std::string text = _state.complaint(&isError); !text.empty())
      how += " " + text + ".";
    if (!_notice.empty())
      how += " " + _notice;
    if (isError)
      _status.error(how);
    else if (!_notice.empty() || !_state.complaint().empty())
      _status.warning(how);
    else
      _status.ok(how);
  }

  bool isUnderWay() const {
    return _state.power == PhPjLinkPower::Cooling ||
           _state.power == PhPjLinkPower::WarmingUp || Clock::now() < _settled;
  }

  void fail(const std::string &why) {
    _socket.reset();
    _step = Step::Idle;
    _request = {};
    _next = Clock::now() + _settings.poll();
    {
      // What it was told has been tried, and waits; a step does not.
      std::lock_guard lock(_impl->mutex);
      for (auto &[order, wanted] : _impl->wanted)
        wanted.session = _session;
      _impl->steps.clear();
    }
    const std::string text =
        std::format("{}: {}; trying again.", describe(), why);
    if (text != _trouble)
      PH_LOG_WARN("PJLink {}", text);
    _trouble = text;
    _status.error(text);
    // Another may be in its place when something is there again.
    _class = 0;
    _told.clear();
    _unknown.clear();
    _silences.clear();
    _state = {};
    publish();
  }

  void refuse(const std::string &why) {
    _socket.reset();
    _step = Step::Idle;
    _refused = true;
    _state = {};
    publish();
    _refuse(why);
  }

  void publish() {
    std::vector<std::shared_ptr<PhActuator>> switches;
    {
      std::lock_guard lock(_impl->mutex);
      _impl->state = _state;
      switches = _impl->switches;
    }
    const auto measured = [&](Order order) -> std::optional<bool> {
      switch (order) {
      case Order::Power:
        if (_state.power == PhPjLinkPower::Unknown)
          return std::nullopt;
        return _state.power == PhPjLinkPower::On;
      case Order::VideoMute:
        return _state.videoMute;
      case Order::AudioMute:
        return _state.audioMute;
      case Order::Freeze:
        return _state.freeze;
      default:
        return std::nullopt;
      }
    };
    for (size_t i = 0; i < switches.size(); ++i)
      if (const auto on = measured(kSwitches[i].first))
        switches[i]->setFeedback(*on ? 1.0f : 0.0f);
  }

  std::shared_ptr<Impl> _impl;
  const Impl::Settings _settings;
  const std::string _password;
  PhStatus &_status;
  Refuse _refuse;

  std::unique_ptr<PhTcpSocket> _socket;
  Step _step = Step::Idle;
  Clock::time_point _deadline;
  Clock::time_point _next; // to ask it again
  Clock::time_point _settled;
  uint64_t _session = 0;
  std::string _received;
  std::string _digest; // of the password, until the first command
  Scheme _scheme = Scheme::Unknown;
  std::deque<Request> _queue;
  Request _request; // the one that waits for its answer
  bool _asked = false;
  bool _hasAnswered = false;
  bool _introduced = false;
  bool _refused = false;

  int _class = 0;                 // 0 until it said
  std::set<std::string> _told;    // what does not change, and is known
  std::set<std::string> _unknown; // what it does not know
  std::map<std::string, int> _silences;
  PhPjLinkState _state;
  std::string _notice; // of a command it would not take
  std::string _trouble;
};

} // namespace

PhPjLinkResource::PhPjLinkResource() : _impl(std::make_shared<Impl>()) {
  std::vector<std::shared_ptr<PhActuator>> switches;
  for (const auto &[order, name] : kSwitches) {
    auto actuator = std::make_shared<PhActuator>(PhActuatorType::Switch, name);
    actuator->setHandler(
        [weak = std::weak_ptr<Impl>(_impl), order = order](float target) {
          if (const auto impl = weak.lock())
            impl->want(order, target > 0.5f ? "1" : "0");
        });
    switches.push_back(std::move(actuator));
  }
  _impl->switches = switches;
  setActuators(std::move(switches));
}

PhPjLinkResource::~PhPjLinkResource() {
  stopDriver();
  for (const auto &actuator : _impl->switches)
    actuator->setHandler(nullptr);
}

std::unique_ptr<PhDeviceResource::Driver>
PhPjLinkResource::openDriver(std::string &) {
  Impl::Settings settings;
  {
    std::lock_guard lock(_impl->mutex);
    settings = _impl->settings;
  }
  if (settings.host.empty()) {
    statusReporter().info("Give its address in Host.");
    return nullptr;
  }
  std::string password = settings.password.value_or("");
  if (!settings.password && !settings.credential.empty()) {
    const auto secret = phSecret(settings.credential);
    if (!secret) {
      refuseUntilChanged(phNoSecretMessage(settings.credential), {"test"});
      return nullptr;
    }
    password = *secret;
  }
  return std::make_unique<Projector>(
      _impl, std::move(settings), std::move(password), statusReporter(),
      [this](const std::string &why) { refuseUntilChanged(why, {"test"}); });
}

void PhPjLinkResource::onEnable() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->inUse = true;
  }
  PhDeviceResource::onEnable();
}

void PhPjLinkResource::onDisable() {
  PhDeviceResource::onDisable();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->inUse = false;
    _impl->wanted.clear();
    _impl->steps.clear();
  }
  // What it was told is not what it is doing any more.
  for (const auto &actuator : _impl->switches)
    actuator->reset();
}

bool PhPjLinkResource::setPower(bool on) {
  return _impl->want(Order::Power, on ? "1" : "0");
}
bool PhPjLinkResource::selectInput(const std::string &input) {
  return !input.empty() && _impl->want(Order::Input, input);
}
bool PhPjLinkResource::muteVideo(bool mute) {
  return _impl->want(Order::VideoMute, mute ? "1" : "0");
}
bool PhPjLinkResource::muteAudio(bool mute) {
  return _impl->want(Order::AudioMute, mute ? "1" : "0");
}
bool PhPjLinkResource::freeze(bool freeze) {
  return _impl->want(Order::Freeze, freeze ? "1" : "0");
}
bool PhPjLinkResource::stepVolume(bool louder) {
  return _impl->step("SVOL", louder);
}
bool PhPjLinkResource::stepMicrophone(bool louder) {
  return _impl->step("MVOL", louder);
}
void PhPjLinkResource::test() { restartDriver(); }

PhPjLinkState PhPjLinkResource::state() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->state;
}
std::string PhPjLinkResource::input() const {
  const PhPjLinkState now = state();
  return now.input.empty() ? std::string() : now.labelOf(now.input);
}
std::string PhPjLinkResource::inputOptions() const {
  const PhPjLinkState now = state();
  std::string lines;
  for (const auto &input : now.inputs)
    lines += (lines.empty() ? "" : "\n") + now.labelOf(input.code);
  return lines;
}
std::string PhPjLinkResource::projectorName() const {
  const PhPjLinkState now = state();
  std::string text = now.name;
  for (const std::string &each : {now.maker, now.model})
    if (!each.empty())
      text += (text.empty() ? "" : " ") + each;
  return text;
}
int PhPjLinkResource::lampHours() const {
  int most = 0;
  for (const auto &lamp : state().lamps)
    most = std::max(most, lamp.hours);
  return most;
}

void PhPjLinkResource::setTestPassword(const std::string &password) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->settings.password = password;
  }
  restartDriver();
}
void PhPjLinkResource::setTestPace(std::chrono::milliseconds poll) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->settings.pace = poll;
  }
  restartDriver();
}

#define PH_PJLINK_SETTING(Type, Arg, Get, Set)                                 \
  Type PhPjLinkResource::Get() const {                                         \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->settings.Get;                                                \
  }                                                                            \
  void PhPjLinkResource::Set(Arg value) {                                      \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->settings.Get == value)                                        \
        return;                                                                \
      _impl->settings.Get = value;                                             \
    }                                                                          \
    restartDriver();                                                           \
    notifyPropertyChanged(#Get);                                               \
  }
PH_PJLINK_SETTING(std::string, const std::string &, host, setHost)
PH_PJLINK_SETTING(int, int, port, setPort)
PH_PJLINK_SETTING(std::string, const std::string &, credential, setCredential)
#undef PH_PJLINK_SETTING

double PhPjLinkResource::pollInterval() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->settings.pollInterval;
}
void PhPjLinkResource::setPollInterval(double seconds) {
  seconds = seconds >= 1.0 ? std::min(seconds, 3600.0) : 1.0;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->settings.pollInterval == seconds)
      return;
    _impl->settings.pollInterval = seconds;
  }
  restartDriver();
  notifyPropertyChanged("pollInterval");
}

PH_REGISTRATION {
  PhEnum<PhPjLinkPower>("PjLinkPower")
      .module("PJLink")
      .value("Unknown", PhPjLinkPower::Unknown)
      .value("Off", PhPjLinkPower::Off)
      .value("On", PhPjLinkPower::On)
      .value("Cooling", PhPjLinkPower::Cooling)
      .value("WarmingUp", PhPjLinkPower::WarmingUp);

  using R = PhPjLinkResource;
  PhType<R>("PjLinkResource")
      .module("PJLink")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "device-tv")
      .typeMeta(PhMeta::Label, "PJLink Projector")
      .typeMeta(PhMeta::Description,
                "A projector or a display on the network that speaks PJLink: "
                "switched on and off, its input chosen, picture and sound "
                "muted, and how it is doing.")
      .property("host", &R::host, &R::setHost)
      .meta(PhMeta::Description,
            "Its address or name. PJLink has to be on in its network menu.")
      .property("port", &R::port, &R::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description, "4352 for all but a few.")
      .property("credential", &R::credential, &R::setCredential)
      .meta(PhMeta::Description,
            "The name of the secret that is its PJLink password, which this "
            "machine's settings (Credentials) or the launch (--secret "
            "name=...) give. Empty for one without. After fixing a refused "
            "one, press Test.")
      .property("pollInterval", &R::pollInterval, &R::setPollInterval)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 3600.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How often it is asked how it is. Commands do not wait for it.")
      .readOnlyProperty("power", &R::power)
      .meta(PhMeta::Transient)
      .readOnlyProperty("input", &R::input)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The input it shows.")
      .readOnlyProperty("projectorName", &R::projectorName)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Label, "Projector")
      .meta(PhMeta::Description, "Its name, maker and model.")
      .readOnlyProperty("lampHours", &R::lampHours)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "h")
      .meta(PhMeta::Description, "Of the lamp longest in use.")
      .method("setPower", &R::setPower)
      .params({"on"})
      .meta(PhMeta::Description, "Switch it on, or to standby.")
      .method("selectInput", &R::selectInput)
      .params({"input"})
      .meta(PhMeta::Description,
            "Show an input: its name (HDMI 1), its kind and number (Digital "
            "1) or its code (31).")
      .method("muteVideo", &R::muteVideo)
      .params({"mute"})
      .method("muteAudio", &R::muteAudio)
      .params({"mute"})
      .method("freeze", &R::freeze)
      .params({"freeze"})
      .meta(PhMeta::Description, "Hold the picture (class 2).")
      .method("stepVolume", &R::stepVolume)
      .params({"louder"})
      .meta(PhMeta::Description, "The speaker, one step up or down (class 2).")
      .method("stepMicrophone", &R::stepMicrophone)
      .params({"louder"})
      .meta(PhMeta::Description,
            "The microphone, one step up or down (class 2).")
      .method("inputOptions", &R::inputOptions)
      .meta(PhMeta::ReadOnly)
      .method("test", &R::test)
      .meta(PhMeta::Description,
            "Connect to it again now, also after it refused the password.");
}
