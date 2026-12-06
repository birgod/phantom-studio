#include "network/PhHttpClient.hpp"

#include <algorithm>
#include <cctype>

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

} // namespace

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
  explicit Impl(const std::string &url) : client(url) {}
};

PhHttpClient::PhHttpClient(const std::string &baseUrl)
    : _impl(std::make_unique<Impl>(baseUrl)) {
  _impl->client.set_follow_location(true);
  _impl->client.set_keep_alive(true);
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

PhHttpClient::Response PhHttpClient::get(const std::string &path,
                                         const Headers &headers) {
  return fromResult(_impl->client.Get(path, merged(_impl->defaults, headers)));
}

PhHttpClient::Response PhHttpClient::post(const std::string &path,
                                          const std::string &body,
                                          const std::string &contentType,
                                          const Headers &headers) {
  return fromResult(_impl->client.Post(path, merged(_impl->defaults, headers),
                                       body, contentType));
}

PhHttpClient::Response PhHttpClient::put(const std::string &path,
                                         const std::string &body,
                                         const std::string &contentType,
                                         const Headers &headers) {
  return fromResult(_impl->client.Put(path, merged(_impl->defaults, headers),
                                      body, contentType));
}

PhHttpClient::Response PhHttpClient::patch(const std::string &path,
                                           const std::string &body,
                                           const std::string &contentType,
                                           const Headers &headers) {
  return fromResult(_impl->client.Patch(path, merged(_impl->defaults, headers),
                                        body, contentType));
}

PhHttpClient::Response PhHttpClient::del(const std::string &path,
                                         const Headers &headers) {
  return fromResult(
      _impl->client.Delete(path, merged(_impl->defaults, headers)));
}

int PhHttpClient::postStream(
    const std::string &path, const std::string &body,
    const std::string &contentType,
    const std::function<bool(const char *, size_t)> &onData,
    const Headers &headers, std::string *errorBody) {
  httplib::Request request;
  request.method = "POST";
  request.path = path;
  request.headers = merged(_impl->defaults, headers);
  request.set_header("Content-Type", contentType);
  request.body = body;
  int status = 0;
  // The status arrives before the body: it decides where the body goes.
  request.response_handler = [&](const httplib::Response &response) {
    status = response.status;
    return true;
  };
  request.content_receiver = [&](const char *data, size_t length, size_t,
                                 size_t) {
    if (status >= 200 && status < 300)
      return onData(data, length);
    if (errorBody)
      errorBody->append(data, length);
    return true;
  };
  auto res = _impl->client.send(request);
  // Stopped by onData is what the caller asked for, not a failure.
  if (!res && res.error() != httplib::Error::Canceled)
    return 0;
  return status != 0 ? status : (res ? res->status : 0);
}

int PhHttpClient::getStream(
    const std::string &path,
    const std::function<bool(const char *, size_t)> &onData,
    const Headers &headers) {
  int status = 0;
  auto res = _impl->client.Get(
      path, merged(_impl->defaults, headers),
      [&](const httplib::Response &response) {
        status = response.status;
        return true;
      },
      [&](const char *data, size_t len) { return onData(data, len); });
  if (!res) {
    return 0;
  }
  return status != 0 ? status : res->status;
}
