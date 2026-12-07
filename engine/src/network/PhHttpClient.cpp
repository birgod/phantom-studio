#include "network/PhHttpClient.hpp"

#include "network/PhIpAddress.hpp"
#include "network/PhRetry.hpp"
#include "network/PhUrl.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <thread>

#include <httplib.h>

namespace {

httplib::Headers merged(const httplib::Headers &defaults,
                        const PhHttpClient::Headers &extra) {
  httplib::Headers h = defaults;
  for (const auto &[k, v] : extra) {
    h.emplace(k, v);
  }
  return h;
}

PhHttpClient::Response fromResult(const httplib::Result &res) {
  PhHttpClient::Response r;
  if (!res) {
    r.error = httplib::to_string(res.error());
    return r;
  }
  r.status = res->status;
  r.body = res->body;
  for (const auto &[k, v] : res->headers) {
    r.headers[k] = v;
  }
  return r;
}

bool retryable(const PhHttpClient::Response &response) {
  switch (response.status) {
  case 0: // stopped by cancel() or by onData: not for asking again
    return response.error != "Canceled" &&
           response.error != httplib::to_string(httplib::Error::Canceled);
  case 408:
  case 425:
  case 429:
  case 500:
  case 502:
  case 503:
  case 504:
  case 529:
    return true;
  default:
    return false;
  }
}

std::string lower(std::string text) {
  for (auto &c : text)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

std::string environment(const char *name) {
  const char *value = std::getenv(name);
  return value ? std::string(value) : std::string();
}

// "https://user@host:8443" -> "host".
std::string hostOf(std::string base) {
  if (const size_t scheme = base.find("://"); scheme != std::string::npos)
    base.erase(0, scheme + 3);
  if (const size_t at = base.rfind('@'); at != std::string::npos)
    base.erase(0, at + 1);
  if (base.starts_with('[')) // an IPv6 address
    return base.substr(1, base.find(']') - 1);
  return base.substr(0, base.find(':'));
}

bool exempt(const std::string &host, const std::string &noProxy) {
  size_t at = 0;
  while (at < noProxy.size()) {
    const size_t end = noProxy.find_first_of(", ", at);
    std::string entry = lower(noProxy.substr(at, end - at));
    at = end == std::string::npos ? noProxy.size() : end + 1;
    if (entry.empty())
      continue;
    if (entry == "*")
      return true;
    if (entry.front() == '.')
      entry.erase(0, 1);
    if (const size_t colon = entry.rfind(':');
        colon != std::string::npos && entry.find(':') == colon)
      entry.erase(colon); // host:port: the host is what is compared
    if (host == entry || host.ends_with("." + entry))
      return true;
  }
  return false;
}

} // namespace

std::string phProxyFor(const std::string &url) {
  const std::string host = lower(hostOf(phSplitUrl(url).first));
  if (host.empty() || PhIpAddress::isLoopbackHost(host))
    return {};
  std::string noProxy = environment("no_proxy");
  if (noProxy.empty())
    noProxy = environment("NO_PROXY");
  if (exempt(host, noProxy))
    return {};
  const bool secure = lower(url).starts_with("https://");
  std::string proxy = environment(secure ? "https_proxy" : "http_proxy");
  if (proxy.empty())
    proxy = environment(secure ? "HTTPS_PROXY" : "HTTP_PROXY");
  return proxy;
}

std::string PhHttpClient::Response::header(const std::string &key) const {
  if (auto it = headers.find(key); it != headers.end())
    return it->second;
  for (const auto &[name, value] : headers) {
    if (name.size() == key.size() &&
        std::equal(name.begin(), name.end(), key.begin(), [](char a, char b) {
          return std::tolower(static_cast<unsigned char>(a)) ==
                 std::tolower(static_cast<unsigned char>(b));
        }))
      return value;
  }
  return {};
}

std::pair<std::string, std::string> phSplitUrl(const std::string &url) {
  const size_t schemeEnd = url.find("://");
  const size_t pathStart =
      url.find('/', schemeEnd == std::string::npos ? 0 : schemeEnd + 3);
  if (pathStart == std::string::npos)
    return {url, "/"};
  return {url.substr(0, pathStart), url.substr(pathStart)};
}

struct PhHttpClient::Impl {
  httplib::Client client;
  httplib::Headers defaults;
  RetryPolicy policy;

  // cancel() against a request in flight: httplib forgets a stop that comes
  // just before its send starts, so it is said again until the request ends.
  std::mutex mutex;
  std::condition_variable woken;
  std::atomic<bool> cancelled{false};
  std::atomic<int> inFlight{0};
  std::optional<std::stop_callback<std::function<void()>>> onStop;

  explicit Impl(const std::string &url) : client(url) {}

  void cancel() {
    {
      std::lock_guard lock(mutex);
      cancelled = true;
    }
    woken.notify_all();
    client.stop();
    for (int i = 0; i < 40 && inFlight > 0; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      client.stop();
    }
  }

  static Response canceled(int attempts) {
    Response response;
    response.error = "Canceled";
    response.attempts = attempts;
    return response;
  }

  // false when cancelled meanwhile.
  bool sleep(std::chrono::milliseconds wait) {
    std::unique_lock lock(mutex);
    return !woken.wait_for(lock, wait, [&] { return cancelled.load(); });
  }

  // `send` once, and again as the policy says. `safe`: sending it twice does
  // its work once. `again` is asked too, for a stream that delivered some.
  template <typename Send>
  Response withRetries(bool safe, Send &&send,
                       const std::function<bool()> &again = {}) {
    for (int attempt = 1;; ++attempt) {
      if (cancelled)
        return canceled(attempt);
      ++inFlight;
      Response response = send();
      --inFlight;
      if (cancelled)
        return canceled(attempt);
      response.attempts = attempt;
      if (attempt > policy.retries || !(safe || policy.unsafeToo) ||
          !retryable(response) || (again && !again()))
        return response;
      std::chrono::milliseconds wait =
          phBackoff(policy.firstDelay, attempt, policy.longestDelay);
      if (const auto asked = phRetryAfter(response.header("Retry-After"))) {
        if (*asked > policy.longestRetryAfter)
          return response;
        wait = *asked;
      }
      if (!sleep(wait))
        return canceled(attempt);
    }
  }

  void proxy(const std::string &url) {
    if (url.empty()) {
      client.set_proxy("", -1);
      return;
    }
    std::string rest = url;
    if (const size_t scheme = rest.find("://"); scheme != std::string::npos)
      rest.erase(0, scheme + 3);
    rest = rest.substr(0, rest.find('/'));
    if (const size_t at = rest.rfind('@'); at != std::string::npos) {
      const std::string login = rest.substr(0, at);
      const size_t colon = login.find(':');
      client.set_proxy_basic_auth(phUrlDecode(login.substr(0, colon)),
                                  colon == std::string::npos
                                      ? std::string()
                                      : phUrlDecode(login.substr(colon + 1)));
      rest.erase(0, at + 1);
    }
    int port = 80;
    if (const size_t colon = rest.rfind(':');
        colon != std::string::npos &&
        rest.find(']', colon) == std::string::npos) {
      try {
        port = std::stoi(rest.substr(colon + 1));
      } catch (...) {
      }
      rest.erase(colon);
    }
    if (rest.size() > 2 && rest.front() == '[' && rest.back() == ']')
      rest = rest.substr(1, rest.size() - 2);
    client.set_proxy(rest, port);
  }
};

PhHttpClient::PhHttpClient(const std::string &baseUrl)
    : _impl(std::make_unique<Impl>(baseUrl)) {
  _impl->client.set_follow_location(true);
  _impl->client.set_keep_alive(true);
  _impl->proxy(phProxyFor(baseUrl));
}

PhHttpClient::~PhHttpClient() = default;
PhHttpClient::PhHttpClient(PhHttpClient &&) noexcept = default;
PhHttpClient &PhHttpClient::operator=(PhHttpClient &&) noexcept = default;

void PhHttpClient::setDefaultHeader(const std::string &key,
                                    const std::string &value) {
  _impl->defaults.emplace(key, value);
}

void PhHttpClient::setBearerToken(const std::string &token) {
  _impl->defaults.erase("Authorization");
  _impl->defaults.emplace("Authorization", "Bearer " + token);
}

void PhHttpClient::setConnectionTimeout(int seconds) {
  _impl->client.set_connection_timeout(seconds, 0);
}
void PhHttpClient::setReadTimeout(int seconds) {
  _impl->client.set_read_timeout(seconds, 0);
}
void PhHttpClient::setFollowRedirects(bool enable) {
  _impl->client.set_follow_location(enable);
}
void PhHttpClient::setVerifyPeer(bool enable) {
  _impl->client.enable_server_certificate_verification(enable);
}
void PhHttpClient::setCaCertPath(const std::string &path) {
  _impl->client.set_ca_cert_path(path);
}
void PhHttpClient::setRetryPolicy(const RetryPolicy &policy) {
  _impl->policy = policy;
}
void PhHttpClient::setProxy(const std::string &url) { _impl->proxy(url); }

void PhHttpClient::cancel() { _impl->cancel(); }
bool PhHttpClient::cancelled() const { return _impl->cancelled; }

void PhHttpClient::setStopToken(std::stop_token stop) {
  _impl->onStop.reset();
  _impl->onStop.emplace(std::move(stop),
                        [impl = _impl.get()] { impl->cancel(); });
}

PhHttpClient::Response PhHttpClient::get(const std::string &path,
                                         const Headers &headers) {
  return _impl->withRetries(true, [&] {
    return fromResult(
        _impl->client.Get(path, merged(_impl->defaults, headers)));
  });
}

PhHttpClient::Response PhHttpClient::post(const std::string &path,
                                          const std::string &body,
                                          const std::string &contentType,
                                          const Headers &headers) {
  return _impl->withRetries(false, [&] {
    return fromResult(_impl->client.Post(path, merged(_impl->defaults, headers),
                                         body, contentType));
  });
}

PhHttpClient::Response PhHttpClient::put(const std::string &path,
                                         const std::string &body,
                                         const std::string &contentType,
                                         const Headers &headers) {
  return _impl->withRetries(true, [&] {
    return fromResult(_impl->client.Put(path, merged(_impl->defaults, headers),
                                        body, contentType));
  });
}

PhHttpClient::Response PhHttpClient::patch(const std::string &path,
                                           const std::string &body,
                                           const std::string &contentType,
                                           const Headers &headers) {
  return _impl->withRetries(false, [&] {
    return fromResult(_impl->client.Patch(
        path, merged(_impl->defaults, headers), body, contentType));
  });
}

PhHttpClient::Response PhHttpClient::del(const std::string &path,
                                         const Headers &headers) {
  return _impl->withRetries(true, [&] {
    return fromResult(
        _impl->client.Delete(path, merged(_impl->defaults, headers)));
  });
}

int PhHttpClient::postStream(
    const std::string &path, const std::string &body,
    const std::string &contentType,
    const std::function<bool(const char *, size_t)> &onData,
    const Headers &headers, std::string *errorBody) {
  // Asked again only while nothing has reached onData.
  bool delivered = false;
  const Response response = _impl->withRetries(
      false,
      [&] {
        httplib::Request request;
        request.method = "POST";
        request.path = path;
        request.headers = merged(_impl->defaults, headers);
        request.set_header("Content-Type", contentType);
        request.body = body;
        Response out;
        std::string failed;
        // The status arrives before the body: it decides where the body goes.
        request.response_handler = [&](const httplib::Response &response) {
          out.status = response.status;
          for (const auto &[k, v] : response.headers)
            out.headers[k] = v;
          return true;
        };
        request.content_receiver = [&](const char *data, size_t length, size_t,
                                       size_t) {
          if (out.status >= 200 && out.status < 300) {
            delivered = true;
            return onData(data, length);
          }
          failed.append(data, length);
          return true;
        };
        auto res = _impl->client.send(request);
        if (errorBody)
          *errorBody = failed;
        // Stopped by onData is what the caller asked for, not a failure.
        if (!res && (res.error() != httplib::Error::Canceled || !delivered)) {
          out.status = 0;
          out.error = httplib::to_string(res.error());
        } else if (out.status == 0 && res) {
          out.status = res->status;
        }
        return out;
      },
      [&] { return !delivered; });
  return response.status;
}

int PhHttpClient::getStream(
    const std::string &path,
    const std::function<bool(const char *, size_t)> &onData,
    const Headers &headers) {
  bool delivered = false;
  const Response response = _impl->withRetries(
      true,
      [&] {
        Response out;
        auto res = _impl->client.Get(
            path, merged(_impl->defaults, headers),
            [&](const httplib::Response &response) {
              out.status = response.status;
              for (const auto &[k, v] : response.headers)
                out.headers[k] = v;
              return true;
            },
            [&](const char *data, size_t len) {
              delivered = true;
              return onData(data, len);
            });
        if (!res) {
          out.status = 0;
          out.error = httplib::to_string(res.error());
        } else if (out.status == 0) {
          out.status = res->status;
        }
        return out;
      },
      [&] { return !delivered; });
  return response.status;
}
