#include "network/PhHttpAccess.hpp"

#include "core/PhBase64.hpp"
#include "core/PhString.hpp"
#include "network/PhIpAddress.hpp"

#include <string_view>

namespace {

// "[::1]:8108" and "localhost:8108" without their port.
std::string_view hostOf(std::string_view host) {
  const size_t colon = host.rfind(':');
  const size_t bracket = host.rfind(']');
  if (colon == std::string_view::npos ||
      (bracket != std::string_view::npos && colon < bracket))
    return host;
  return host.substr(0, colon);
}

} // namespace

bool phGivesPassword(const PhHttpServer::Request &request,
                     const std::string &user, const std::string &password) {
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
  return (user.empty() || decoded->substr(0, colon) == user) &&
         decoded->substr(colon + 1) == password;
}

void phAskForPassword(PhHttpServer::Reply &reply) {
  reply.set(401, "Unauthorized");
  reply.headers.emplace_back("WWW-Authenticate",
                             "Basic realm=\"Phantom\", charset=\"UTF-8\"");
}

bool phIsOwnRequest(const PhHttpServer::Request &request, bool localOnly) {
  const std::string host = request.header("Host");
  if (localOnly && !PhIpAddress::isLoopbackHost(hostOf(host)))
    return false;
  const std::string origin = request.header("Origin");
  if (origin.empty())
    return true;
  const size_t scheme = origin.find("://");
  return scheme != std::string::npos &&
         PhString::equalsIgnoreCase(origin.substr(scheme + 3), host);
}

bool phAsksByLocalName(const PhHttpServer::Request &request) {
  const std::string whole = request.header("Host");
  std::string_view host = hostOf(whole);
  if (host.size() > 2 && host.front() == '[' && host.back() == ']')
    host = host.substr(1, host.size() - 2);
  if (host.empty())
    return false;
  constexpr std::string_view kLocal = ".local";
  return host.find('.') == std::string_view::npos ||
         (host.size() > kLocal.size() &&
          PhString::equalsIgnoreCase(host.substr(host.size() - kLocal.size()),
                                     kLocal)) ||
         PhIpAddress::fromString(std::string(host)).has_value();
}
