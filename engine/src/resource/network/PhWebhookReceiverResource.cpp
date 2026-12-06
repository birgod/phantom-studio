#include "resource/network/PhWebhookReceiverResource.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "network/PhHttpRouter.hpp"
#include "network/PhIpAddress.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhCredentialSettings.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <format>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_set>

namespace {

using Clock = std::chrono::steady_clock;

// What recent() keeps, and of each body.
constexpr size_t kRecent = 20;
constexpr size_t kRecentBody = 4096;
// Ids remembered to know a resend by.
constexpr size_t kSeen = 1000;
// FromGraph deliveries waiting at once; past it, 503. Each holds one of the
// server's threads, which every route on the port shares.
constexpr int kMostWaiting = 4;

PhHttpServer::Reply json(int status, std::string body) {
  PhHttpServer::Reply reply;
  reply.set(status, std::move(body), "application/json");
  return reply;
}

bool isLoopback(const std::string &address) {
  return address.starts_with("127.") || address == "::1" ||
         address == "localhost";
}

int64_t unixNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

struct Settings {
  std::string address = "0.0.0.0";
  int port = 8107;
  std::string path = "/webhook";
  std::vector<std::string> methods = {"POST"};
  PhWebhookAuth auth; // its secret is filled in when it opens
  std::string credential;
  PhWebhookReply reply = PhWebhookReply::Immediately;
  double replyTimeout = 10.0;
  int queueLimit = 1000;
  std::string tlsCertificate;
  std::string tlsKey;
  std::string publicUrl;
  bool trustProxy = false;
  int maxBodySize = 1 << 20;
};

std::string urlOf(const Settings &s) {
  std::string path = s.path;
  if (!s.publicUrl.empty()) {
    std::string base = s.publicUrl;
    while (!base.empty() && base.back() == '/')
      base.pop_back();
    return base + path;
  }
  const std::string host =
      s.address == "0.0.0.0" || s.address.empty() ? "localhost" : s.address;
  return std::format("{}://{}:{}{}",
                     s.tlsCertificate.empty() ? "http" : "https", host, s.port,
                     path);
}

} // namespace

struct PhWebhookPendingReply::State {
  std::mutex mutex;
  std::condition_variable answered;
  std::optional<PhHttpServer::Reply> reply;
  bool closed = false;

  bool answer(PhHttpServer::Reply r) {
    {
      std::lock_guard lock(mutex);
      if (closed || reply)
        return false;
      reply = std::move(r);
    }
    answered.notify_all();
    return true;
  }
  void close() {
    {
      std::lock_guard lock(mutex);
      closed = true;
    }
    answered.notify_all();
  }
};

PhWebhookPendingReply::PhWebhookPendingReply(std::shared_ptr<State> state)
    : _state(std::move(state)) {}

bool PhWebhookPendingReply::answer(int status, std::string body,
                                   std::string contentType) {
  PhHttpServer::Reply reply;
  reply.set(status, std::move(body), std::move(contentType));
  return _state->answer(std::move(reply));
}

bool PhWebhookPendingReply::isOpen() const {
  std::lock_guard lock(_state->mutex);
  return !_state->closed && !_state->reply;
}

struct PhWebhookListener::Inbox {
  std::vector<std::string> events;
  std::mutex mutex;
  std::deque<Taken> arrived;

  bool wants(const std::string &event) const {
    return events.empty() || std::ranges::find(events, event) != events.end();
  }
};

struct PhWebhookReceiverResource::Impl {
  mutable std::mutex settingsMutex;
  Settings settings;
  PhStatus *status = nullptr;
  PhSignal<PhWebhookDelivery> receivedSignal;

  // Whether the route serves; false answers 503 at once.
  std::atomic<bool> accepting{false};
  std::atomic<int> waiting{0};

  mutable std::mutex mutex; // all below
  std::vector<std::weak_ptr<PhWebhookListener::Inbox>> inboxes;
  std::deque<std::string> recent;
  std::deque<std::string> seenOrder;
  std::unordered_set<std::string> seen;
  std::vector<std::shared_ptr<PhWebhookPendingReply::State>> pending;
  int refused = 0;
  int dropped = 0;
  std::string url;

  Settings snapshot() const {
    std::lock_guard lock(settingsMutex);
    return settings;
  }

  void remember(std::string entry) {
    recent.push_back(std::move(entry));
    while (recent.size() > kRecent)
      recent.pop_front();
  }

  // A resend has the id of one taken already.
  bool seenBefore(const std::string &id) {
    if (id.empty())
      return false;
    if (!seen.insert(id).second)
      return true;
    seenOrder.push_back(id);
    if (seenOrder.size() > kSeen) {
      seen.erase(seenOrder.front());
      seenOrder.pop_front();
    }
    return false;
  }

  void refuse(const std::string &why, const PhWebhookDelivery &delivery) {
    int count;
    {
      std::lock_guard lock(mutex);
      count = ++refused;
      rememberRefusal(why, delivery);
    }
    status->warning(
        std::format("Listening at {}; {} refused: {} (last from {})", url,
                    count, why, delivery.from));
  }

  // A refused call, with why, for recent().
  void rememberRefusal(const std::string &why,
                       const PhWebhookDelivery &delivery);

  // Ends what waits for an answer, with 503.
  void closeAll() {
    std::vector<std::shared_ptr<PhWebhookPendingReply::State>> open;
    {
      std::lock_guard lock(mutex);
      open.swap(pending);
    }
    for (const auto &state : open)
      state->close();
  }

  void serve(const Settings &s, const PhHttpServer::Request &request,
             PhHttpServer::Reply &reply, const std::shared_ptr<Impl> &self);
};

void PhWebhookReceiverResource::Impl::rememberRefusal(
    const std::string &why, const PhWebhookDelivery &delivery) {
  std::string entry = phWebhookDeliveryJson(delivery, kRecentBody);
  // {"...": ...} -> {"refused": "why", "...": ...}
  std::string quoted;
  for (const char c : why)
    quoted += c == '"' || c == '\\' ? std::string("\\") + c : std::string(1, c);
  entry.insert(1, std::format("\"refused\":\"{}\",", quoted));
  remember(std::move(entry));
}

void PhWebhookReceiverResource::Impl::serve(
    const Settings &s, const PhHttpServer::Request &request,
    PhHttpServer::Reply &reply, const std::shared_ptr<Impl> &self) {
  if (!accepting) {
    reply = json(503, R"({"error":"not in use"})");
    return;
  }
  std::string from = request.remoteAddress;
  if (s.trustProxy) {
    const std::string forwarded = request.header("X-Forwarded-For");
    if (!forwarded.empty())
      from = forwarded.substr(0, forwarded.find(','));
  }
  const int64_t now = unixNs();
  PhWebhookDelivery delivery =
      phWebhookDelivery(s.auth, request, std::move(from), now);

  if (const std::string why =
          phWebhookRefusal(s.auth, request, now / 1'000'000'000);
      !why.empty()) {
    refuse(why, delivery);
    reply = json(401, R"({"error":"unauthorized"})");
    return;
  }
  if (auto handshake = phWebhookHandshake(s.auth, request)) {
    reply = std::move(*handshake);
    return;
  }

  const bool fromGraph = s.reply == PhWebhookReply::FromGraph;
  std::shared_ptr<PhWebhookPendingReply::State> state;
  if (fromGraph) {
    if (++waiting > kMostWaiting) {
      --waiting;
      reply = json(503, R"({"error":"busy"})");
      return;
    }
    state = std::make_shared<PhWebhookPendingReply::State>();
  }
  const auto answer = state ? std::make_shared<PhWebhookPendingReply>(state)
                            : std::shared_ptr<PhWebhookPendingReply>();

  int taken = 0;
  std::vector<std::shared_ptr<PhWebhookPendingReply>> overflowed;
  {
    std::lock_guard lock(mutex);
    if (seenBefore(delivery.id)) {
      if (fromGraph)
        --waiting;
      reply = json(200, R"({"ok":true,"duplicate":true})");
      return;
    }
    remember(phWebhookDeliveryJson(delivery, kRecentBody));
    std::erase_if(inboxes, [](const auto &weak) { return weak.expired(); });
    for (const auto &weak : inboxes) {
      const auto inbox = weak.lock();
      if (!inbox || !inbox->wants(delivery.event))
        continue;
      std::lock_guard inboxLock(inbox->mutex);
      inbox->arrived.push_back({delivery, answer});
      while (inbox->arrived.size() > static_cast<size_t>(s.queueLimit)) {
        if (inbox->arrived.front().reply)
          overflowed.push_back(inbox->arrived.front().reply);
        inbox->arrived.pop_front();
        ++dropped;
      }
      ++taken;
    }
    if (state && taken > 0)
      pending.push_back(state);
  }
  for (const auto &late : overflowed)
    late->answer(503, R"({"error":"too many waiting"})", "application/json");
  if (!overflowed.empty())
    status->warning(std::format("Listening at {}; {} dropped: nothing took "
                                "them in time (queueLimit)",
                                url, dropped));

  if (!receivedSignal.empty()) {
    PhEngine::getInstance().post(
        [self, delivery] { self->receivedSignal.notify(delivery); });
  }

  if (!fromGraph || taken == 0) {
    if (fromGraph)
      --waiting;
    reply = json(200, R"({"ok":true})");
    return;
  }

  std::unique_lock lock(state->mutex);
  state->answered.wait_for(
      lock, std::chrono::duration<double>(s.replyTimeout),
      [&] { return state->reply.has_value() || state->closed; });
  if (state->reply) {
    reply = std::move(*state->reply);
  } else {
    reply = state->closed ? json(503, R"({"error":"not in use"})")
                          : json(504, R"({"error":"no reply in time"})");
    state->closed = true;
  }
  lock.unlock();
  --waiting;
  std::lock_guard pendingLock(mutex);
  std::erase(pending, state);
}

namespace {

class ReceiverDriver final : public PhDeviceResource::Driver {
public:
  ReceiverDriver(std::shared_ptr<PhWebhookReceiverResource::Impl> impl,
                 PhHttpRouter::Route route, std::string url)
      : _impl(std::move(impl)), _route(route), _url(std::move(url)) {}

  ~ReceiverDriver() override {
    // New requests are turned away, and those waiting for the graph let go,
    // before the route goes: removing it waits for them.
    _impl->accepting = false;
    _impl->closeAll();
    PhHttpRouter::shared().remove(_route);
  }

  bool pump(std::chrono::milliseconds budget) override {
    // The server's threads do the work.
    std::this_thread::sleep_for(
        std::min(budget, std::chrono::milliseconds(100)));
    return true;
  }

  std::string describe() const override { return "Listening at " + _url; }

private:
  std::shared_ptr<PhWebhookReceiverResource::Impl> _impl;
  PhHttpRouter::Route _route;
  std::string _url;
};

} // namespace

PhWebhookListener::PhWebhookListener(
    std::shared_ptr<PhWebhookReceiverResource::Impl> impl,
    std::shared_ptr<Inbox> inbox)
    : _impl(std::move(impl)), _inbox(std::move(inbox)) {}

PhWebhookListener::~PhWebhookListener() {
  std::lock_guard lock(_impl->mutex);
  std::erase_if(_impl->inboxes, [&](const auto &weak) {
    const auto inbox = weak.lock();
    return !inbox || inbox == _inbox;
  });
}

std::vector<PhWebhookListener::Taken> PhWebhookListener::take() {
  std::lock_guard lock(_inbox->mutex);
  std::vector<Taken> taken(std::make_move_iterator(_inbox->arrived.begin()),
                           std::make_move_iterator(_inbox->arrived.end()));
  _inbox->arrived.clear();
  return taken;
}

PhWebhookReceiverResource::PhWebhookReceiverResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->status = &status();
}

PhWebhookReceiverResource::~PhWebhookReceiverResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhWebhookReceiverResource::openDriver(std::string &why) {
  Settings s = _impl->snapshot();
  if (s.path.empty() || s.path.front() != '/') {
    status().info("Give its path, from /.");
    return nullptr;
  }
  if (s.auth.scheme != PhWebhookScheme::None) {
    if (s.credential.empty()) {
      status().info("Name its secret (credential): the one its sender signs "
                    "with.");
      return nullptr;
    }
    const auto secret = phSecret(s.credential);
    if (!secret) {
      why = std::format("No secret '{}' on this machine: set it in the "
                        "settings (Credentials) or give --secret {}=...",
                        s.credential, s.credential);
      return nullptr;
    }
    s.auth.secret = *secret;
  } else if (!isLoopback(s.address)) {
    why = "Reachable from other machines but checks nothing: choose a "
          "scheme (a Token at least), or listen on 127.0.0.1.";
    return nullptr;
  }
  const auto address = PhIpAddress::fromString(s.address);
  if (!address) {
    why = std::format("'{}' is not an address to listen on.", s.address);
    return nullptr;
  }
  PhHttpRouter::Tls tls;
  if (!s.tlsCertificate.empty()) {
    tls.certPath = PhFilePath::resolveString(s.tlsCertificate);
    tls.keyPath = PhFilePath::resolveString(s.tlsKey);
  }

  {
    std::lock_guard lock(_impl->mutex);
    _impl->url = urlOf(s);
    _impl->refused = 0;
    _impl->dropped = 0;
  }
  _impl->accepting = true;
  auto served = std::make_shared<Settings>(std::move(s));
  const PhHttpRouter::Route route = PhHttpRouter::shared().add(
      PhEndpoint(*address, static_cast<uint16_t>(served->port)), served->path,
      served->methods,
      [impl = _impl, served](const PhHttpServer::Request &request,
                             PhHttpServer::Reply &reply) {
        impl->serve(*served, request, reply, impl);
      },
      why, static_cast<size_t>(served->maxBodySize), tls);
  if (route == 0) {
    _impl->accepting = false;
    return nullptr;
  }
  return std::make_unique<ReceiverDriver>(_impl, route, urlOf(*served));
}

std::chrono::milliseconds PhWebhookReceiverResource::retryInterval() const {
  // A port another program holds is not let go of within the second.
  return std::chrono::seconds(3);
}

std::string PhWebhookReceiverResource::url() const {
  return urlOf(_impl->snapshot());
}

std::string PhWebhookReceiverResource::recent() const {
  std::lock_guard lock(_impl->mutex);
  std::string out = "[";
  for (const auto &entry : _impl->recent) {
    if (out.size() > 1)
      out += ',';
    out += entry;
  }
  return out + "]";
}

std::unique_ptr<PhWebhookListener>
PhWebhookReceiverResource::listen(std::vector<std::string> events) {
  auto inbox = std::make_shared<PhWebhookListener::Inbox>();
  inbox->events = std::move(events);
  {
    std::lock_guard lock(_impl->mutex);
    _impl->inboxes.push_back(inbox);
  }
  return std::make_unique<PhWebhookListener>(_impl, std::move(inbox));
}

PhSignal<PhWebhookDelivery> &PhWebhookReceiverResource::received() {
  return _impl->receivedSignal;
}

// A setting the route is served with: changing it serves it again.
#define PH_WEBHOOK_SETTING(Type, Arg, Get, Set, field, name)                   \
  Type PhWebhookReceiverResource::Get() const {                                \
    std::lock_guard lock(_impl->settingsMutex);                                \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhWebhookReceiverResource::Set(Arg value) {                             \
    {                                                                          \
      std::lock_guard lock(_impl->settingsMutex);                              \
      if (_impl->settings.field == value)                                      \
        return;                                                                \
      _impl->settings.field = value;                                           \
    }                                                                          \
    restartDriver();                                                           \
    notifyPropertyChanged(name);                                               \
  }

#define PH_WEBHOOK_TEXT(Get, Set, field, name)                                 \
  PH_WEBHOOK_SETTING(std::string, const std::string &, Get, Set, field, name)

PH_WEBHOOK_TEXT(getAddress, setAddress, address, "address")
PH_WEBHOOK_SETTING(int, int, getPort, setPort, port, "port")
PH_WEBHOOK_TEXT(getPath, setPath, path, "path")
PH_WEBHOOK_SETTING(std::vector<std::string>, const std::vector<std::string> &,
                   getMethods, setMethods, methods, "methods")
PH_WEBHOOK_SETTING(PhWebhookScheme, PhWebhookScheme, getScheme, setScheme,
                   auth.scheme, "scheme")
PH_WEBHOOK_TEXT(getCredential, setCredential, credential, "credential")
PH_WEBHOOK_TEXT(getTokenHeader, setTokenHeader, auth.tokenHeader, "tokenHeader")
PH_WEBHOOK_TEXT(getSignatureHeader, setSignatureHeader, auth.signatureHeader,
                "signatureHeader")
PH_WEBHOOK_SETTING(PhHmacAlgorithm, PhHmacAlgorithm, getAlgorithm, setAlgorithm,
                   auth.algorithm, "algorithm")
PH_WEBHOOK_SETTING(PhDigestEncoding, PhDigestEncoding, getEncoding, setEncoding,
                   auth.encoding, "encoding")
PH_WEBHOOK_TEXT(getPrefix, setPrefix, auth.prefix, "prefix")
PH_WEBHOOK_TEXT(getIdHeader, setIdHeader, auth.idHeader, "idHeader")
PH_WEBHOOK_TEXT(getEventHeader, setEventHeader, auth.eventHeader, "eventHeader")
PH_WEBHOOK_SETTING(PhWebhookReply, PhWebhookReply, getReply, setReply, reply,
                   "reply")
PH_WEBHOOK_SETTING(double, double, getReplyTimeout, setReplyTimeout,
                   replyTimeout, "replyTimeout")
PH_WEBHOOK_SETTING(int, int, getQueueLimit, setQueueLimit, queueLimit,
                   "queueLimit")
PH_WEBHOOK_TEXT(getTlsCertificate, setTlsCertificate, tlsCertificate,
                "tlsCertificate")
PH_WEBHOOK_TEXT(getTlsKey, setTlsKey, tlsKey, "tlsKey")
PH_WEBHOOK_TEXT(getPublicUrl, setPublicUrl, publicUrl, "publicUrl")
PH_WEBHOOK_SETTING(bool, bool, getTrustProxy, setTrustProxy, trustProxy,
                   "trustProxy")
PH_WEBHOOK_SETTING(int, int, getMaxBodySize, setMaxBodySize, maxBodySize,
                   "maxBodySize")

int PhWebhookReceiverResource::getTolerance() const {
  std::lock_guard lock(_impl->settingsMutex);
  return static_cast<int>(_impl->settings.auth.toleranceSeconds);
}
void PhWebhookReceiverResource::setTolerance(int seconds) {
  {
    std::lock_guard lock(_impl->settingsMutex);
    if (_impl->settings.auth.toleranceSeconds == seconds)
      return;
    _impl->settings.auth.toleranceSeconds = seconds;
  }
  restartDriver();
  notifyPropertyChanged("tolerance");
}

PH_REGISTRATION {
  // What the scheme-only rows are shown for.
  constexpr int kToken = static_cast<int>(PhWebhookScheme::Token);
  constexpr int kHmac = static_cast<int>(PhWebhookScheme::Hmac);

  PhEnum<PhWebhookReply>("WebhookReply")
      .module("Resource")
      .value("Immediately", PhWebhookReply::Immediately)
      .value("FromGraph", PhWebhookReply::FromGraph);

  PhType<PhWebhookReceiverResource>("WebhookReceiverResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::AssetIcon, "webhook")
      .type_meta("label", std::string("Webhook Receiver"))
      .type_meta(PhMeta::Description,
                 "An address other services call when something happens -- a "
                 "GitHub push, a payment, the end of an n8n workflow. It "
                 "serves while something uses it (a Webhook Receive node), "
                 "checks each call as its scheme says and drops a resend.")
      .property("address", &PhWebhookReceiverResource::getAddress,
                &PhWebhookReceiverResource::setAddress)
      .meta(PhMeta::Description,
            "Where it listens: 0.0.0.0 for every network, 127.0.0.1 for this "
            "machine only. Off this machine it needs a scheme.")
      .property("port", &PhWebhookReceiverResource::getPort,
                &PhWebhookReceiverResource::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "Its port. Receivers (and HTTP Server nodes) on the same address "
            "and port share it, apart by path.")
      .property("path", &PhWebhookReceiverResource::getPath,
                &PhWebhookReceiverResource::setPath)
      .meta(PhMeta::Description, "Its path, from /: /hooks/github.")
      .property("methods", &PhWebhookReceiverResource::getMethods,
                &PhWebhookReceiverResource::setMethods)
      .meta(PhMeta::Description,
            "The methods it takes: POST, as most senders call; GET for one "
            "that calls with its query alone.")
      .property("scheme", &PhWebhookReceiverResource::getScheme,
                &PhWebhookReceiverResource::setScheme)
      .meta(PhMeta::Description,
            "How a caller proves itself: a named service's own signature, a "
            "Token in a header, an Hmac of the body, or None (this machine "
            "only).")
      .property("credential", &PhWebhookReceiverResource::getCredential,
                &PhWebhookReceiverResource::setCredential)
      .meta(PhMeta::Description,
            "The name of the secret, which this machine's settings "
            "(Credentials) or the launch (--secret name=...) give: the secret "
            "is never saved with the project.")
      .property("tokenHeader", &PhWebhookReceiverResource::getTokenHeader,
                &PhWebhookReceiverResource::setTokenHeader)
      .meta(PhMeta::EditorVisibleWhen, "scheme")
      .meta(PhMeta::EditorVisibleEquals, kToken)
      .meta(PhMeta::Description,
            "Token: the header with it. Authorization carries \"Bearer "
            "<token>\", any other the token alone.")
      .property("signatureHeader",
                &PhWebhookReceiverResource::getSignatureHeader,
                &PhWebhookReceiverResource::setSignatureHeader)
      .meta(PhMeta::EditorVisibleWhen, "scheme")
      .meta(PhMeta::EditorVisibleEquals, kHmac)
      .meta(PhMeta::Description, "Hmac: the header with the signature.")
      .property("algorithm", &PhWebhookReceiverResource::getAlgorithm,
                &PhWebhookReceiverResource::setAlgorithm)
      .meta(PhMeta::EditorVisibleWhen, "scheme")
      .meta(PhMeta::EditorVisibleEquals, kHmac)
      .meta(PhMeta::Description, "Hmac: the hash it signs with.")
      .property("encoding", &PhWebhookReceiverResource::getEncoding,
                &PhWebhookReceiverResource::setEncoding)
      .meta(PhMeta::EditorVisibleWhen, "scheme")
      .meta(PhMeta::EditorVisibleEquals, kHmac)
      .meta(PhMeta::Description, "Hmac: how the signature is written.")
      .property("prefix", &PhWebhookReceiverResource::getPrefix,
                &PhWebhookReceiverResource::setPrefix)
      .meta(PhMeta::EditorVisibleWhen, "scheme")
      .meta(PhMeta::EditorVisibleEquals, kHmac)
      .meta(PhMeta::Description,
            "Hmac: what comes before the signature (sha256=).")
      .property("idHeader", &PhWebhookReceiverResource::getIdHeader,
                &PhWebhookReceiverResource::setIdHeader)
      .meta(PhMeta::Description,
            "None, Token, Hmac: the header naming a delivery, so a resend is "
            "dropped. A named service has its own.")
      .property("eventHeader", &PhWebhookReceiverResource::getEventHeader,
                &PhWebhookReceiverResource::setEventHeader)
      .meta(PhMeta::Description,
            "None, Token, Hmac: the header naming its kind of event. A "
            "named service has its own.")
      .property("tolerance", &PhWebhookReceiverResource::getTolerance,
                &PhWebhookReceiverResource::setTolerance)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How far the time a call was signed may be from now (Standard "
            "Webhooks, Slack, Stripe): one sent again later is refused.")
      .property("reply", &PhWebhookReceiverResource::getReply,
                &PhWebhookReceiverResource::setReply)
      .meta(PhMeta::Description,
            "Immediately: 200 once it is checked and taken. FromGraph: what "
            "Webhook Receive's reply says, for a caller that reads the "
            "answer.")
      .property("replyTimeout", &PhWebhookReceiverResource::getReplyTimeout,
                &PhWebhookReceiverResource::setReplyTimeout)
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Max, 300.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "FromGraph: how long a call waits for the graph's reply before "
            "504.")
      .property("queueLimit", &PhWebhookReceiverResource::getQueueLimit,
                &PhWebhookReceiverResource::setQueueLimit)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "How many deliveries wait for a listener at most; past it the "
            "oldest are dropped.")
      .property("tlsCertificate", &PhWebhookReceiverResource::getTlsCertificate,
                &PhWebhookReceiverResource::setTlsCertificate)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::Description,
            "A certificate (PEM) to serve HTTPS with. Keep its key outside "
            "the project (user://): what is in the project is exported "
            "with it.")
      .property("tlsKey", &PhWebhookReceiverResource::getTlsKey,
                &PhWebhookReceiverResource::setTlsKey)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::Description, "The certificate's private key (PEM).")
      .property("publicUrl", &PhWebhookReceiverResource::getPublicUrl,
                &PhWebhookReceiverResource::setPublicUrl)
      .meta(PhMeta::Description,
            "The address senders reach it by, through a tunnel or a proxy "
            "(https://hooks.example.com): what url() says.")
      .property("trustProxy", &PhWebhookReceiverResource::getTrustProxy,
                &PhWebhookReceiverResource::setTrustProxy)
      .meta(PhMeta::Description,
            "Take the caller's address from X-Forwarded-For: only behind a "
            "proxy that sets it, as anyone can send it.")
      .property("maxBodySize", &PhWebhookReceiverResource::getMaxBodySize,
                &PhWebhookReceiverResource::setMaxBodySize)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Unit, "B")
      .meta(PhMeta::Description, "A larger body is refused (413).")
      .method("url", &PhWebhookReceiverResource::url)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "Where senders send to: publicUrl's, or this machine's.")
      .method("recent", &PhWebhookReceiverResource::recent)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The last 20 calls, refused ones with why, as a JSON array: "
            "what came, to write a JSON Get path for.")
      .signal("received", &PhWebhookReceiverResource::received);
}
