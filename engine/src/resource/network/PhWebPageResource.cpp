#include "resource/network/PhWebPageResource.hpp"

#include "core/PhBase64.hpp"
#include "network/PhHttpPendingReply.hpp"
#include "network/PhHttpRouter.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhUrl.hpp"
#include "network/PhWebPage.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhCredentialSettings.hpp"

#include <algorithm>
#include <atomic>
#include <deque>
#include <format>
#include <mutex>
#include <thread>

#include <nlohmann/json.hpp>

namespace {

// Sends waiting for their answer at once; past it, 503. Each holds one of the
// server's threads, shared with every route on the port.
constexpr int kMostWaiting = 24;
// Kept for a listener that does not take them; past it the oldest go.
constexpr size_t kMostKept = 1000;

struct Settings {
  std::string address = "127.0.0.1";
  int port = 8108;
  std::string path = "/page";
  std::string user;
  std::string credential;
  double replyTimeout = 120.0;
  std::string tlsCertificate;
  std::string tlsKey;
  std::string publicUrl;
  bool trustProxy = false;
  int maxBodySize = 32 << 20;
};

std::string urlOf(const Settings &s) {
  if (!s.publicUrl.empty()) {
    std::string base = s.publicUrl;
    while (!base.empty() && base.back() == '/')
      base.pop_back();
    return base + s.path;
  }
  const std::string host =
      s.address == "0.0.0.0" || s.address.empty() ? "localhost" : s.address;
  return std::format("{}://{}:{}{}",
                     s.tlsCertificate.empty() ? "http" : "https", host, s.port,
                     s.path);
}

PhHttpServer::Reply answerOf(bool json, int status, const std::string &why) {
  PhHttpServer::Reply reply;
  if (json)
    reply.set(status, nlohmann::json({{"error", why}}).dump(),
              "application/json");
  else
    reply.set(status, phMessagePageHtml("Not sent", why, true),
              "text/html; charset=utf-8");
  return reply;
}

PhWebPageSubmission submissionOf(const PhHttpServer::Request &request,
                                 std::string from) {
  PhWebPageSubmission s;
  s.from = std::move(from);
  const std::string type = request.header("Content-Type");
  if (type.find("json") != std::string::npos) {
    s.json = true;
    const auto json = nlohmann::json::parse(request.body, nullptr, false, true);
    if (json.is_object())
      for (const auto &[name, value] : json.items())
        s.fields[name] =
            value.is_string() ? value.get<std::string>() : value.dump();
    return s;
  }
  for (const auto &part : request.form) {
    if (!part.filename.empty())
      s.files.push_back(part);
    else
      s.fields[part.name] = part.content;
  }
  if (request.form.empty())
    for (auto &[name, value] : phFormDecode(request.body))
      s.fields[name] = std::move(value);
  return s;
}

} // namespace

struct PhWebPageListener::Inbox {
  std::mutex mutex;
  std::string html;
  std::deque<PhWebPageTaken> items;
};

struct PhWebPageResource::Impl {
  mutable std::mutex settingsMutex;
  Settings settings;
  PhStatus *status = nullptr;

  std::atomic<bool> accepting{false};
  std::atomic<int> waiting{0};

  mutable std::mutex mutex; // all below
  // The last is served.
  std::vector<std::shared_ptr<PhWebPageListener::Inbox>> inboxes;
  std::vector<std::shared_ptr<PhHttpPendingReply>> pending;
  std::string password; // of `credential`, while it serves

  Settings snapshot() const {
    std::lock_guard lock(settingsMutex);
    return settings;
  }

  std::shared_ptr<PhWebPageListener::Inbox> served() const {
    std::lock_guard lock(mutex);
    return inboxes.empty() ? nullptr : inboxes.back();
  }

  void closeAll() {
    std::vector<std::shared_ptr<PhHttpPendingReply>> open;
    {
      std::lock_guard lock(mutex);
      open.swap(pending);
    }
    for (const auto &reply : open)
      reply->close();
  }

  bool allowed(const Settings &s, const PhHttpServer::Request &request) const {
    std::string password;
    {
      std::lock_guard lock(mutex);
      password = this->password;
    }
    if (password.empty())
      return true;
    const std::string header = request.header("Authorization");
    if (!header.starts_with("Basic "))
      return false;
    const auto decoded = phBase64Decode(header.substr(6));
    if (!decoded)
      return false;
    const size_t colon = decoded->find(':');
    if (colon == std::string::npos)
      return false;
    return (s.user.empty() || decoded->substr(0, colon) == s.user) &&
           decoded->substr(colon + 1) == password;
  }

  void serve(const Settings &s, const PhHttpServer::Request &request,
             PhHttpServer::Reply &reply);
};

void PhWebPageResource::Impl::serve(const Settings &s,
                                    const PhHttpServer::Request &request,
                                    PhHttpServer::Reply &reply) {
  const bool isGet = request.method == "GET";
  if (!accepting) {
    reply = answerOf(!isGet, 503, "Not in use.");
    return;
  }
  if (!allowed(s, request)) {
    reply.set(401, "Unauthorized");
    reply.headers.emplace_back("WWW-Authenticate",
                               "Basic realm=\"Phantom\", charset=\"UTF-8\"");
    return;
  }
  const auto inbox = served();
  if (isGet) {
    if (!inbox) {
      reply = answerOf(false, 503,
                       "Nothing serves this page now: play its workflow.");
      return;
    }
    std::lock_guard lock(inbox->mutex);
    reply.set(200, inbox->html, "text/html; charset=utf-8");
    return;
  }

  std::string from = request.remoteAddress;
  if (s.trustProxy) {
    const std::string forwarded = request.header("X-Forwarded-For");
    if (!forwarded.empty())
      from = forwarded.substr(0, forwarded.find(','));
  }
  PhWebPageTaken taken{submissionOf(request, std::move(from)),
                       std::make_shared<PhHttpPendingReply>()};
  const bool json = taken.submission.json;
  if (!inbox) {
    reply = answerOf(json, 503, "Nothing listens now: play its workflow.");
    return;
  }
  if (++waiting > kMostWaiting) {
    --waiting;
    reply = answerOf(json, 503, "Busy: try again in a moment.");
    return;
  }
  const auto answer = taken.reply;
  {
    std::lock_guard lock(mutex);
    pending.push_back(answer);
  }
  {
    std::lock_guard lock(inbox->mutex);
    inbox->items.push_back(std::move(taken));
    while (inbox->items.size() > kMostKept) {
      inbox->items.front().reply->close();
      inbox->items.pop_front();
    }
  }
  bool timedOut = false;
  if (auto answered =
          answer->wait(std::chrono::duration<double>(s.replyTimeout), timedOut))
    reply = std::move(*answered);
  else
    reply = timedOut ? answerOf(json, 504, "No answer in time.")
                     : answerOf(json, 503, "Not in use.");
  --waiting;
  std::lock_guard lock(mutex);
  std::erase(pending, answer);
}

namespace {

class PageDriver final : public PhDeviceResource::Driver {
public:
  PageDriver(std::shared_ptr<PhWebPageResource::Impl> impl,
             PhHttpRouter::Route route, std::string url)
      : _impl(std::move(impl)), _route(route), _url(std::move(url)) {}

  ~PageDriver() override {
    // Turned away and let go of before the route goes: removing it waits
    // for them.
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

  std::string describe() const override { return "Serving " + _url; }

private:
  std::shared_ptr<PhWebPageResource::Impl> _impl;
  PhHttpRouter::Route _route;
  std::string _url;
};

} // namespace

PhWebPageListener::PhWebPageListener(
    std::shared_ptr<PhWebPageResource::Impl> impl, std::shared_ptr<Inbox> inbox)
    : _impl(std::move(impl)), _inbox(std::move(inbox)) {}

PhWebPageListener::~PhWebPageListener() {
  {
    std::lock_guard lock(_impl->mutex);
    std::erase(_impl->inboxes, _inbox);
  }
  std::lock_guard lock(_inbox->mutex);
  for (auto &item : _inbox->items)
    item.reply->close();
  _inbox->items.clear();
}

void PhWebPageListener::setPage(std::string html) {
  std::lock_guard lock(_inbox->mutex);
  _inbox->html = std::move(html);
}

std::vector<PhWebPageTaken> PhWebPageListener::take() {
  std::lock_guard lock(_inbox->mutex);
  std::vector<PhWebPageTaken> taken(
      std::make_move_iterator(_inbox->items.begin()),
      std::make_move_iterator(_inbox->items.end()));
  _inbox->items.clear();
  return taken;
}

PhWebPageResource::PhWebPageResource() : _impl(std::make_shared<Impl>()) {
  _impl->status = &status();
}

PhWebPageResource::~PhWebPageResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhWebPageResource::openDriver(std::string &why) {
  const Settings s = _impl->snapshot();
  if (s.path.empty() || s.path.front() != '/') {
    status().info("Give its path, from /.");
    return nullptr;
  }
  std::string password;
  if (!s.credential.empty()) {
    const auto secret = phSecret(s.credential);
    if (!secret) {
      why = phNoSecretMessage(s.credential);
      return nullptr;
    }
    password = *secret;
  } else if (!PhIpAddress::isLoopbackHost(s.address)) {
    why = "Reachable from other machines with no password: name one "
          "(credential), or listen on 127.0.0.1.";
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
    _impl->password = std::move(password);
  }
  _impl->accepting = true;
  auto served = std::make_shared<Settings>(s);
  const PhHttpRouter::Route route = PhHttpRouter::shared().add(
      PhEndpoint(*address, static_cast<uint16_t>(served->port)), served->path,
      {"GET", "POST"},
      [impl = _impl, served](const PhHttpServer::Request &request,
                             PhHttpServer::Reply &reply) {
        impl->serve(*served, request, reply);
      },
      why, static_cast<size_t>(served->maxBodySize), tls);
  if (route == 0) {
    _impl->accepting = false;
    return nullptr;
  }
  return std::make_unique<PageDriver>(_impl, route, urlOf(*served));
}

std::chrono::milliseconds PhWebPageResource::retryInterval() const {
  // A port another program holds is not let go of within the second.
  return std::chrono::seconds(3);
}

std::string PhWebPageResource::url() const { return urlOf(_impl->snapshot()); }

std::unique_ptr<PhWebPageListener> PhWebPageResource::listen(std::string html) {
  auto inbox = std::make_shared<PhWebPageListener::Inbox>();
  inbox->html = std::move(html);
  {
    std::lock_guard lock(_impl->mutex);
    _impl->inboxes.push_back(inbox);
  }
  return std::make_unique<PhWebPageListener>(_impl, std::move(inbox));
}

// A setting the route is served with: changing it serves it again.
#define PH_PAGE_SETTING(Type, Arg, Get, Set, field, name)                      \
  Type PhWebPageResource::Get() const {                                        \
    std::lock_guard lock(_impl->settingsMutex);                                \
    return _impl->settings.field;                                              \
  }                                                                            \
  void PhWebPageResource::Set(Arg value) {                                     \
    {                                                                          \
      std::lock_guard lock(_impl->settingsMutex);                              \
      if (_impl->settings.field == value)                                      \
        return;                                                                \
      _impl->settings.field = value;                                           \
    }                                                                          \
    restartDriver();                                                           \
    notifyPropertyChanged(name);                                               \
  }

#define PH_PAGE_TEXT(Get, Set, field, name)                                    \
  PH_PAGE_SETTING(std::string, const std::string &, Get, Set, field, name)

PH_PAGE_TEXT(getAddress, setAddress, address, "address")
PH_PAGE_SETTING(int, int, getPort, setPort, port, "port")
PH_PAGE_TEXT(getPath, setPath, path, "path")
PH_PAGE_TEXT(getUser, setUser, user, "user")
PH_PAGE_TEXT(getCredential, setCredential, credential, "credential")
PH_PAGE_SETTING(double, double, getReplyTimeout, setReplyTimeout, replyTimeout,
                "replyTimeout")
PH_PAGE_TEXT(getTlsCertificate, setTlsCertificate, tlsCertificate,
             "tlsCertificate")
PH_PAGE_TEXT(getTlsKey, setTlsKey, tlsKey, "tlsKey")
PH_PAGE_TEXT(getPublicUrl, setPublicUrl, publicUrl, "publicUrl")
PH_PAGE_SETTING(bool, bool, getTrustProxy, setTrustProxy, trustProxy,
                "trustProxy")
PH_PAGE_SETTING(int, int, getMaxBodySize, setMaxBodySize, maxBodySize,
                "maxBodySize")

#undef PH_PAGE_TEXT
#undef PH_PAGE_SETTING

PH_REGISTRATION {
  PhType<PhWebPageResource>("WebPageResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("Web Page"))
      .type_meta(PhMeta::Description,
                 "A page people use, served for a workflow: the chat of a "
                 "Chat Trigger or the form of a Form Trigger. What is sent "
                 "waits for the workflow's answer.")
      .property("address", &PhWebPageResource::getAddress,
                &PhWebPageResource::setAddress)
      .meta(PhMeta::Description,
            "Where to listen: 127.0.0.1 is this machine only; 0.0.0.0 every "
            "network, which needs a password (credential).")
      .property("port", &PhWebPageResource::getPort,
                &PhWebPageResource::setPort)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "Shared with the Web Pages and Webhook Receivers on the same "
            "address.")
      .property("path", &PhWebPageResource::getPath,
                &PhWebPageResource::setPath)
      .meta(PhMeta::Description, "The page's path, from /.")
      .property("user", &PhWebPageResource::getUser,
                &PhWebPageResource::setUser)
      .meta(PhMeta::Description,
            "The user name the password goes with; any when empty.")
      .property("credential", &PhWebPageResource::getCredential,
                &PhWebPageResource::setCredential)
      .meta(PhMeta::Description,
            "The name of the secret that is the page's password (HTTP "
            "Basic), from this machine's settings or the launch; none "
            "asked for when empty.")
      .property("replyTimeout", &PhWebPageResource::getReplyTimeout,
                &PhWebPageResource::setReplyTimeout)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long a sender waits for the workflow's answer.")
      .property("tlsCertificate", &PhWebPageResource::getTlsCertificate,
                &PhWebPageResource::setTlsCertificate)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::Description,
            "A PEM certificate to serve it over HTTPS, with tlsKey.")
      .property("tlsKey", &PhWebPageResource::getTlsKey,
                &PhWebPageResource::setTlsKey)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::Description, "The certificate's PEM private key.")
      .property("publicUrl", &PhWebPageResource::getPublicUrl,
                &PhWebPageResource::setPublicUrl)
      .meta(PhMeta::Description,
            "Where people reach it from outside (a tunnel, a proxy), without "
            "the path: what url says.")
      .property("trustProxy", &PhWebPageResource::getTrustProxy,
                &PhWebPageResource::setTrustProxy)
      .meta(PhMeta::Description,
            "Take who sent it from X-Forwarded-For: only behind a proxy you "
            "run.")
      .property("maxBodySize", &PhWebPageResource::getMaxBodySize,
                &PhWebPageResource::setMaxBodySize)
      .meta(PhMeta::Min, 1024)
      .meta(PhMeta::Unit, "bytes")
      .meta(PhMeta::Description,
            "The most a send may carry, files and all; larger is refused "
            "(413).")
      .readonly_property("url", &PhWebPageResource::url)
      .meta(PhMeta::Description, "Where to open it.");
}
