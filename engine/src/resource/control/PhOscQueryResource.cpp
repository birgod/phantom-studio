#include "resource/control/PhOscQueryResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/PhNumericValue.hpp"
#include "network/PhHttpAccess.hpp"
#include "network/PhHttpRouter.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhMdns.hpp"
#include "network/PhOsc.hpp"
#include "network/PhUdpSocket.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhVariablesResource.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>

#include <nlohmann/json.hpp>

namespace {

// In the order the variables are listed, which is the order they are shown in.
using json = nlohmann::ordered_json;
using Members = std::map<std::string, PhVariant>;

// Each holds one of the server's threads, which every route on the port
// shares, for as long as it is connected.
constexpr int kMostClients = 12;
// How soon a client hears of a change, and what removing the route waits for
// at most.
constexpr auto kPoll = std::chrono::milliseconds(20);
// A renamed asset says nothing of it: looked for now and then.
constexpr auto kLook = std::chrono::seconds(1);
constexpr size_t kMostListenedTo = 4096;
// Every path there is, on a port that others may have some of.
constexpr const char *kEveryPath = "/.*";

struct Settings {
  std::string title;
  std::string address = "127.0.0.1";
  int port = 8109;
  bool advertise = true;
};

std::string urlOf(const Settings &s) {
  const std::string host =
      s.address == "0.0.0.0" || s.address.empty() ? "localhost" : s.address;
  return std::format("http://{}:{}", host, s.port);
}

// A text that is not UTF-8 is no reason to answer nothing.
std::string textOf(const json &value) {
  return value.dump(-1, ' ', false, json::error_handler_t::replace);
}

// A part of an address: without what OSC has other uses for, and unlike the
// ones `taken` before it.
std::string partOf(const std::string &name, std::set<std::string> &taken) {
  std::string part;
  for (const char c : name)
    part +=
        static_cast<unsigned char>(c) <= ' ' ||
                std::string_view("#*,/?[]{}").find(c) != std::string_view::npos
            ? '_'
            : c;
  if (part.empty())
    part = "_";
  std::string own = part;
  for (int i = 2; !taken.insert(own).second; ++i)
    own = std::format("{}_{}", part, i);
  return own;
}

// A variable, as the protocol has it.
struct Method {
  std::string address;
  std::string description;
  std::shared_ptr<PhVariablesResource> variables;
  std::string variable;
  std::string type; // the variable's
  std::optional<std::pair<double, double>> range;

  // How many arguments it has; 0 for one that is shown as a text.
  size_t numbers() const {
    return type == "number"  ? 1
           : type == "vec2"  ? 2
           : type == "vec3"  ? 3
           : type == "color" ? 4
                             : 0;
  }
  // An asset, a node or a document is only to be read: what another program
  // could say of one means nothing here.
  bool canBeSet() const {
    return numbers() > 0 || type == "bool" || type == "string";
  }

  // The arguments of a message that says what it is now.
  json value() const {
    const PhVariant now = variables->value(variable);
    if (type == "bool")
      return json::array({now.toBool()});
    if (const size_t count = numbers(); count > 0) {
      const auto found = PhNumericValue::from(now);
      if (!found || found->count() != count)
        return json::array();
      return json(found->numbers);
    }
    return json::array({phValueText(now)});
  }

  // Without the value: what a client is told anew when it is another.
  json described(bool writable) const {
    json node = {{"FULL_PATH", address}};
    if (!description.empty())
      node["DESCRIPTION"] = description;
    node["ACCESS"] = writable && canBeSet() ? 3 : 1;
    const size_t count = numbers();
    node["TYPE"] = count > 0        ? std::string(count, 'f')
                   : type == "bool" ? "T"
                                    : "s";
    auto limits = range;
    if (type == "color") {
      node["EXTENDED_TYPE"] = {"color.rgba.r", "color.rgba.g", "color.rgba.b",
                               "color.rgba.a"};
      if (!limits)
        limits = {0.0, 1.0};
    }
    if (count > 0 && limits)
      node["RANGE"] =
          json(count, json{{"MIN", limits->first}, {"MAX", limits->second}});
    if (count > 0 && range)
      node["CLIPMODE"] = json(count, "both");
    return node;
  }
  json node(bool writable) const {
    json node = described(writable);
    node["VALUE"] = value();
    if (type == "bool")
      node["TYPE"] = node["VALUE"][0].get<bool>() ? "T" : "F";
    return node;
  }

  // Sets the variable to what the message says. Throws std::invalid_argument
  // when it cannot be that.
  void take(const std::vector<PhVariant> &arguments) const;
};

void Method::take(const std::vector<PhVariant> &arguments) const {
  // ⚠️Nothing (OSC's N and I) would set it back to what it starts with.
  if (arguments.empty() || !arguments.front().isValid())
    throw std::invalid_argument("it says no value");
  const size_t count = numbers();
  if (count == 0 || count == 1) {
    variables->setValue(variable, arguments.front());
    return;
  }
  auto list = std::make_shared<std::vector<PhVariant>>();
  if (type == "color" && arguments.size() == 1 && arguments[0].isInteger()) {
    // OSC's own colour: a byte each, red first.
    const auto rgba = static_cast<uint32_t>(arguments[0].toInteger());
    for (const int shift : {24, 16, 8, 0})
      list->emplace_back(((rgba >> shift) & 0xff) / 255.0);
  } else {
    for (const PhVariant &argument : arguments) {
      if (!argument.isInteger() && !argument.isReal())
        throw std::invalid_argument("it takes numbers");
      list->emplace_back(argument.toReal());
    }
  }
  variables->setValue(variable, PhVariant(std::move(list)));
}

struct Container {
  std::string address;
  std::vector<Method> methods;
};

// Everything there is, as it is now.
struct Tree {
  bool writable = true;
  std::vector<Container> containers;

  const Method *find(const std::string &address) const {
    for (const Container &container : containers)
      for (const Method &method : container.methods)
        if (method.address == address)
          return &method;
    return nullptr;
  }

  template <typename Describe>
  static json contentsOf(const Container &container, const Describe &describe) {
    json contents = json::object();
    for (const Method &method : container.methods)
      contents[method.address.substr(container.address.size() + 1)] =
          describe(method);
    return {{"FULL_PATH", container.address},
            {"ACCESS", 0},
            {"CONTENTS", std::move(contents)}};
  }
  template <typename Describe> json whole(const Describe &describe) const {
    json contents = json::object();
    for (const Container &container : containers)
      contents[container.address.substr(1)] = contentsOf(container, describe);
    return {
        {"FULL_PATH", "/"}, {"ACCESS", 0}, {"CONTENTS", std::move(contents)}};
  }
  // The node at the path; null for none.
  json at(const std::string &path) const {
    const auto describe = [this](const Method &m) { return m.node(writable); };
    if (path == "/")
      return whole(describe);
    for (const Container &container : containers)
      if (container.address == path)
        return contentsOf(container, describe);
    const Method *method = find(path);
    return method ? describe(*method) : json();
  }
  // Another one when a client has to look again.
  std::string revision() const {
    return textOf(
        whole([this](const Method &m) { return m.described(writable); }));
  }
};

} // namespace

struct PhOscQueryResource::Impl {
  mutable std::mutex mutex; // the settings, the assets and `writable`
  Settings settings;
  std::vector<std::shared_ptr<PhVariablesResource>> variables;
  bool writable = true;

  std::atomic<uint64_t> edits{1};
  std::atomic<bool> accepting{false};
  std::atomic<bool> hasWarned{false};
  std::atomic<int> clients{0};

  Settings snapshot() const {
    std::lock_guard lock(mutex);
    return settings;
  }
  Tree tree() const;
  bool mayUse(const Settings &s, const PhHttpServer::Request &request,
              PhHttpServer::Reply &reply) const;
  void serve(const std::string &name, const Settings &s,
             const PhHttpServer::Request &request, PhHttpServer::Reply &reply);
  void follow(PhHttpServer::Socket &socket);
  // Sets what the messages of a packet are for, and says which those were.
  std::vector<std::string> take(std::string_view packet, const Tree &tree);

  void refused(const std::string &why) {
    // One a run: a program that sends it once sends it again and again.
    if (!hasWarned.exchange(true))
      PH_LOG_WARN("OSC Query: {}", why);
  }
};

Tree PhOscQueryResource::Impl::tree() const {
  Tree tree;
  std::vector<std::shared_ptr<PhVariablesResource>> assets;
  {
    std::lock_guard lock(mutex);
    assets = variables;
    tree.writable = writable;
  }
  std::set<std::string> taken;
  for (const auto &asset : assets) {
    if (!asset)
      continue;
    Container container{"/" + partOf(asset->name(), taken), {}};
    std::set<std::string> takenHere;
    const auto list = asset->parameters().getAs<std::vector<PhVariant>>();
    for (const PhVariant &each : list ? *list : std::vector<PhVariant>()) {
      const auto about = each.getAs<Members>();
      if (!about)
        continue;
      const auto text = [&](const char *key) {
        const auto it = about->find(key);
        return it != about->end() && it->second.isString()
                   ? it->second.toString()
                   : std::string();
      };
      Method method;
      method.variables = asset;
      method.variable = text("name");
      method.address =
          container.address + "/" + partOf(method.variable, takenHere);
      method.description = text("description");
      method.type = asset->typeOf(method.variable);
      if (about->contains("min") && about->contains("max"))
        method.range = {about->at("min").toReal(), about->at("max").toReal()};
      container.methods.push_back(std::move(method));
    }
    tree.containers.push_back(std::move(container));
  }
  return tree;
}

std::vector<std::string> PhOscQueryResource::Impl::take(std::string_view packet,
                                                        const Tree &tree) {
  std::vector<PhOscMessage> messages;
  if (std::string why; !phOscDecode(packet, messages, &why))
    refused("a packet is not OSC: " + why);
  std::vector<std::string> set;
  for (const PhOscMessage &message : messages) {
    const bool isPattern =
        message.address.find_first_of("*?[{") != std::string::npos;
    bool any = false;
    const auto offer = [&](const Method &method) {
      any = true;
      if (!tree.writable || !method.canBeSet()) {
        refused(method.address + " is not to be set.");
        return;
      }
      try {
        method.take(message.arguments);
        set.push_back(method.address);
      } catch (const std::invalid_argument &e) {
        refused(std::format("{} ({}): {}.", method.address,
                            phOscFormatArguments(message.arguments), e.what()));
      }
    };
    if (!isPattern) {
      if (const Method *method = tree.find(message.address))
        offer(*method);
    } else {
      for (const Container &container : tree.containers)
        for (const Method &method : container.methods)
          if (phOscMatch(message.address, method.address))
            offer(method);
    }
    if (!any)
      refused("there is no " + message.address);
  }
  return set;
}

bool PhOscQueryResource::Impl::mayUse(const Settings &s,
                                      const PhHttpServer::Request &request,
                                      PhHttpServer::Reply &reply) const {
  if (!accepting) {
    reply.set(503, "Not in use.");
    return false;
  }
  // No password stands between a page in somebody's browser and what is here.
  if (!phIsOwnRequest(request, PhIpAddress::isLoopbackHost(s.address)) ||
      !phAsksByLocalName(request)) {
    reply.set(403, "Not from here.");
    return false;
  }
  return true;
}

void PhOscQueryResource::Impl::serve(const std::string &name, const Settings &s,
                                     const PhHttpServer::Request &request,
                                     PhHttpServer::Reply &reply) {
  if (!mayUse(s, request, reply))
    return;
  const auto answer = [&](const json &body) {
    reply.set(200, textOf(body), "application/json");
    reply.headers.emplace_back("Cache-Control", "no-store");
  };
  if (request.params.contains("HOST_INFO")) {
    // The WebSocket and the OSC port are where this is: said all the same, for
    // those who do not know that this is what no word of it means.
    json extensions;
    for (const char *each :
         {"ACCESS", "VALUE", "RANGE", "CLIPMODE", "DESCRIPTION",
          "EXTENDED_TYPE", "LISTEN", "PATH_CHANGED"})
      extensions[each] = true;
    answer({{"NAME", name},
            {"OSC_PORT", s.port},
            {"OSC_TRANSPORT", "UDP"},
            {"WS_PORT", s.port},
            {"EXTENSIONS", std::move(extensions)}});
    return;
  }
  std::string path = request.path;
  while (path.size() > 1 && path.back() == '/')
    path.pop_back();
  const json node = tree().at(path);
  if (node.is_null()) {
    reply.set(404, "There is no " + path);
    return;
  }
  if (request.params.empty()) {
    answer(node);
    return;
  }
  json asked = json::object();
  for (const auto &[attribute, unused] : request.params) {
    constexpr std::array kKnown = {"FULL_PATH", "CONTENTS",      "TYPE",
                                   "ACCESS",    "VALUE",         "RANGE",
                                   "CLIPMODE",  "EXTENDED_TYPE", "DESCRIPTION"};
    if (std::ranges::find(kKnown, attribute) == kKnown.end()) {
      reply.set(400, "There is no attribute " + attribute);
      return;
    }
    if (node.contains(attribute))
      asked[attribute] = node[attribute];
  }
  answer(asked);
}

void PhOscQueryResource::Impl::follow(PhHttpServer::Socket &socket) {
  struct Client {
    std::atomic<int> &count;
    int number;
    explicit Client(std::atomic<int> &count) : count(count), number(++count) {}
    ~Client() { --count; }
  };
  const Client client(clients);
  if (client.number > kMostClients) {
    refused("too many programs are connected.");
    return;
  }

  // What each that is listened to was said to be; null for nothing yet.
  std::map<std::string, json> listened;
  Tree now;
  std::string revision;
  uint64_t seenChanges = 0;
  uint64_t seenEdits = 0;
  bool isMoving = false;
  bool hasNews = true;
  std::chrono::steady_clock::time_point nextLook;
  const auto look = [&] {
    // Asked for before they are read: what comes after is for the next turn.
    const uint64_t changesNow = PhVariablesResource::changes();
    const uint64_t editsNow = edits;
    const auto time = std::chrono::steady_clock::now();
    if (changesNow == seenChanges && editsNow == seenEdits && time < nextLook)
      return true;
    seenChanges = changesNow;
    seenEdits = editsNow;
    nextLook = time + kLook;
    hasNews = true;
    now = tree();
    std::string another = now.revision();
    if (another == revision)
      return true;
    const bool isFirst = revision.empty();
    revision = std::move(another);
    return isFirst || socket.sendText(
                          textOf({{"COMMAND", "PATH_CHANGED"}, {"DATA", "/"}}));
  };
  const auto command = [&](const std::string &text) {
    const json sent = json::parse(text, nullptr, false);
    if (!sent.is_object() || !sent.contains("COMMAND") ||
        !sent.contains("DATA") || !sent["DATA"].is_string())
      return;
    const std::string path = sent["DATA"].get<std::string>();
    if (sent["COMMAND"] == "LISTEN" && listened.size() < kMostListenedTo) {
      listened.try_emplace(path);
      hasNews = true;
    } else if (sent["COMMAND"] == "IGNORE") {
      listened.erase(path);
    }
  };

  while (accepting) {
    if (!look())
      return;
    if (hasNews || isMoving) {
      hasNews = false;
      isMoving = false;
      for (auto &[address, said] : listened) {
        const Method *method = now.find(address);
        if (!method)
          continue;
        isMoving = isMoving || method->variables->isFading(method->variable);
        json value = method->value();
        if (value == said)
          continue;
        PhOscMessage message{address, {}};
        for (const json &each : value)
          message.arguments.push_back(
              each.is_boolean()  ? PhVariant(each.get<bool>())
              : each.is_number() ? PhVariant(each.get<double>())
                                 : PhVariant(each.get<std::string>()));
        said = std::move(value);
        if (!socket.sendBinary(phOscEncode(message)))
          return;
      }
    }
    std::string message;
    switch (socket.receive(message, kPoll)) {
    case PhHttpServer::Socket::Received::Text:
      command(message);
      break;
    case PhHttpServer::Socket::Received::Binary:
      // Who said it knows: told again, a fader would go back to where it was
      // a moment ago.
      for (const std::string &address : take(message, now))
        if (const auto it = listened.find(address); it != listened.end())
          it->second = now.find(address)->value();
      break;
    case PhHttpServer::Socket::Received::Closed:
      return;
    default:
      break;
    }
  }
}

namespace {

class QueryDriver final : public PhDeviceResource::Driver {
public:
  explicit QueryDriver(std::shared_ptr<PhOscQueryResource::Impl> impl)
      : _impl(std::move(impl)) {
    _impl->hasWarned = false;
    _impl->accepting = true;
  }
  ~QueryDriver() override {
    _advertiser.reset();
    // Let go of before the routes go: removing one waits for them.
    _impl->accepting = false;
    PhHttpRouter::shared().remove(_sockets);
    PhHttpRouter::shared().remove(_nodes);
  }

  bool open(const Settings &s, const std::string &name, std::string &why);

  bool pump(std::chrono::milliseconds budget) override {
    if (!_osc.waitReadable(std::min(budget, std::chrono::milliseconds(100))))
      return true;
    const Tree tree = _impl->tree();
    PhEndpoint from;
    // In turns: a flood is not to keep it from being stopped.
    for (int i = 0; i < 1000; ++i) {
      const long size = _osc.receiveFrom(_buffer.data(), _buffer.size(), from);
      if (size <= 0)
        break;
      _impl->take({_buffer.data(), static_cast<size_t>(size)}, tree);
    }
    return true;
  }

  std::string describe() const override { return "Serving " + _url; }

private:
  std::shared_ptr<PhOscQueryResource::Impl> _impl;
  std::string _url;
  PhHttpRouter::Route _nodes = 0;
  PhHttpRouter::Route _sockets = 0;
  PhUdpSocket _osc;
  std::vector<char> _buffer = std::vector<char>(65536);
  std::unique_ptr<PhMdnsAdvertiser> _advertiser;
};

bool QueryDriver::open(const Settings &s, const std::string &name,
                       std::string &why) {
  const auto address = PhIpAddress::fromString(s.address);
  if (!address) {
    why = std::format("'{}' is not an address to listen on.", s.address);
    return false;
  }
  const PhEndpoint endpoint(*address, static_cast<uint16_t>(s.port));
  if (!_osc.bind(endpoint)) {
    why = std::format("UDP port {} cannot be had (another program has it?).",
                      s.port);
    return false;
  }
  _osc.setBlocking(false);
  auto &router = PhHttpRouter::shared();
  _nodes = router.add(
      endpoint, kEveryPath, {"GET"},
      [impl = _impl, s, name](const PhHttpServer::Request &request,
                              PhHttpServer::Reply &reply) {
        impl->serve(name, s, request, reply);
      },
      why);
  if (_nodes == 0)
    return false;
  _sockets = router.addSocket(
      endpoint, kEveryPath,
      [impl = _impl, s](const PhHttpServer::Request &request,
                        PhHttpServer::Reply &reply) {
        return impl->mayUse(s, request, reply);
      },
      [impl = _impl](const PhHttpServer::Request &,
                     PhHttpServer::Socket &socket) { impl->follow(socket); },
      why);
  if (_sockets == 0)
    return false;
  _url = urlOf(s);
  // Nobody else could reach it on this machine's own address.
  if (s.advertise && !address->isLoopback())
    _advertiser = std::make_unique<PhMdnsAdvertiser>(
        std::vector<PhMdnsService>{{name, "_oscjson._tcp", endpoint.port(), {}},
                                   {name, "_osc._udp", endpoint.port(), {}}},
        *address == PhIpAddress::any() ? PhIpAddress() : *address);
  return true;
}

} // namespace

PhOscQueryResource::PhOscQueryResource() : _impl(std::make_shared<Impl>()) {}

PhOscQueryResource::~PhOscQueryResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhOscQueryResource::openDriver(std::string &why) {
  const Settings s = _impl->snapshot();
  std::string name = s.title.empty() ? this->name() : s.title;
  if (name.empty())
    name = "PhantomStudio";
  auto driver = std::make_unique<QueryDriver>(_impl);
  if (!driver->open(s, name, why))
    return nullptr;
  return driver;
}

std::chrono::milliseconds PhOscQueryResource::retryInterval() const {
  // A port another program holds is not let go of within the second.
  return std::chrono::seconds(3);
}

std::string PhOscQueryResource::url() const { return urlOf(_impl->snapshot()); }

int PhOscQueryResource::clients() const {
  return std::min(_impl->clients.load(), kMostClients);
}

std::vector<std::shared_ptr<PhVariablesResource>>
PhOscQueryResource::variables() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->variables;
}
void PhOscQueryResource::setVariables(
    const std::vector<std::shared_ptr<PhVariablesResource>> &assets) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->variables == assets)
      return;
    _impl->variables = assets;
  }
  ++_impl->edits;
  notifyPropertyChanged("variables");
}

bool PhOscQueryResource::writable() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->writable;
}
void PhOscQueryResource::setWritable(bool writable) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->writable == writable)
      return;
    _impl->writable = writable;
  }
  ++_impl->edits;
  notifyPropertyChanged("writable");
}

// A setting it is served with: changing it serves it again.
#define PH_QUERY_SETTING(Type, Arg, Get, Set, field)                           \
  Type PhOscQueryResource::Get() const {                                       \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhOscQueryResource::Set(Arg value) {                                    \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->settings.field == value)                                      \
        return;                                                                \
      _impl->settings.field = value;                                           \
    }                                                                          \
    restartDriver();                                                           \
    notifyPropertyChanged(#field);                                             \
  }

PH_QUERY_SETTING(std::string, const std::string &, title, setTitle, title)
PH_QUERY_SETTING(std::string, const std::string &, address, setAddress, address)
PH_QUERY_SETTING(int, int, port, setPort, port)
PH_QUERY_SETTING(bool, bool, advertise, setAdvertise, advertise)

#undef PH_QUERY_SETTING

PH_REGISTRATION {
  using R = PhOscQueryResource;
  PhType<R>("OscQueryResource")
      .module("Resource")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Control")
      .typeMeta(PhMeta::AssetIcon, "plug")
      .typeMeta(PhMeta::Label, "OSC Query")
      .typeMeta(PhMeta::Description,
                "The variables of Variables assets for other programs to "
                "find, read and set (OSCQuery), each at its own OSC address, "
                "such as /Show/brightness. Served while a graph with an OSC "
                "Query node plays.")
      .property("variables", &R::variables, &R::setVariables)
      .meta(PhMeta::Description,
            "The Variables assets whose variables are served, each under its "
            "name.")
      .property("writable", &R::writable, &R::setWritable)
      .meta(PhMeta::Description,
            "Whether other programs may set the variables, not only read "
            "them.")
      .property("title", &R::title, &R::setTitle)
      .meta(PhMeta::Description,
            "What other programs find it as; the asset's name when empty.")
      .property("address", &R::address, &R::setAddress)
      .meta(PhMeta::Description,
            "Where to listen: 127.0.0.1 is this machine only; 0.0.0.0 every "
            "network. The protocol has no password: anybody there can read "
            "the variables, and set them while it is writable.")
      .property("port", &R::port, &R::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "The port of the list of variables (TCP), and of the OSC messages "
            "that set them (UDP).")
      .property("advertise", &R::advertise, &R::setAdvertise)
      .meta(PhMeta::Description,
            "Let programs on the same network find it by themselves (mDNS, "
            "Bonjour). Not while it listens on this machine only.")
      .readOnlyProperty("url", &R::url)
      .meta(PhMeta::Description, "Where a program on this machine finds it.")
      .readOnlyProperty("clients", &R::clients)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "How many programs are connected to hear of changes.");
}