#pragma once

#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// A blocking HTTP/HTTPS client. TLS is used automatically when the base URL
// uses the https scheme. Backed by cpp-httplib; that dependency stays in the
// implementation so platform/TLS headers never leak into the public interface.
class PH_API PhHttpClient {
public:
  using Headers = std::vector<std::pair<std::string, std::string>>;

  struct Response {
    int status = 0; // 0 indicates a transport-level failure
    std::string body;
    // Why no answer came, when status is 0 ("Connection", "Read").
    std::string error;
    std::unordered_map<std::string, std::string> headers;

    bool ok() const { return status >= 200 && status < 300; }
    // Any case: a proxy may have lowered it. Exported on its own: a nested
    // type's members are not, by the class's PH_API.
    PH_API std::string header(const std::string &key) const;
  };

  // baseUrl: "http://host:port" or "https://host".
  explicit PhHttpClient(const std::string &baseUrl);
  ~PhHttpClient();

  PhHttpClient(const PhHttpClient &) = delete;
  PhHttpClient &operator=(const PhHttpClient &) = delete;
  PhHttpClient(PhHttpClient &&) noexcept;
  PhHttpClient &operator=(PhHttpClient &&) noexcept;

  void setDefaultHeader(const std::string &key, const std::string &value);
  void setBearerToken(const std::string &token);
  void setConnectionTimeout(int seconds);
  void setReadTimeout(int seconds);
  void setFollowRedirects(bool enable);
  void setVerifyPeer(bool enable);
  void setCaCertPath(const std::string &path);

  Response get(const std::string &path, const Headers &headers = {});
  Response post(const std::string &path, const std::string &body,
                const std::string &contentType = "application/json",
                const Headers &headers = {});
  Response put(const std::string &path, const std::string &body,
               const std::string &contentType = "application/json",
               const Headers &headers = {});
  Response patch(const std::string &path, const std::string &body,
                 const std::string &contentType = "application/json",
                 const Headers &headers = {});
  Response del(const std::string &path, const Headers &headers = {});

  // Streaming GET (chunked / Server-Sent Events). onData returns false to
  // abort. Returns the response status, or 0 on transport failure.
  int getStream(const std::string &path,
                const std::function<bool(const char *, size_t)> &onData,
                const Headers &headers = {});
  // Streaming POST: the body of a successful response is handed to onData as
  // it arrives (onData returns false to stop -- not a failure); an
  // unsuccessful one is collected into `errorBody` instead, so an error's
  // JSON is never read as the data. Returns the status, or 0 on transport
  // failure.
  int postStream(const std::string &path, const std::string &body,
                 const std::string &contentType,
                 const std::function<bool(const char *, size_t)> &onData,
                 const Headers &headers = {}, std::string *errorBody = nullptr);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// "https://host:port/path?query" -> {"https://host:port", "/path?query"}.
PH_API std::pair<std::string, std::string> phSplitUrl(const std::string &url);
