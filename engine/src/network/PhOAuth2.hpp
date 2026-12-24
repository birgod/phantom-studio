#pragma once

#include "network/PhUrl.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <memory>
#include <string>
#include <vector>

// An app registered with an OAuth2 provider (RFC 6749), as this machine
// talks to it.
struct PhOAuth2Client {
  std::string authorizeUrl;
  std::string tokenUrl;
  std::string clientId;
  // Empty for a public client; a desktop app's (Google's) is no secret.
  std::string clientSecret;
  std::vector<std::string> scopes;
  // More for the browser: Google's access_type=offline, a login_hint.
  PhUrlFields authorizeFields;
  // The host the browser is sent back to, on this machine: 127.0.0.1, or
  // localhost for a provider that takes only that (Microsoft).
  std::string redirectHost = "127.0.0.1";
  // For a server that registers no apps (IndieAuth): the app's id is the
  // address the browser is sent back to, and clientId is not used.
  bool isRedirectItsId = false;
  // For a server of the person's own, on their network. The tokens can be read
  // on the way.
  bool allowsPlainHttp = false;
  bool verifyPeer = true;
  std::string caCertPath; // the authority to trust instead of this machine's
  std::chrono::milliseconds timeout{30000};
};

struct PH_API PhOAuth2Token {
  std::string accessToken;
  // Empty when the provider gave none (it keeps the one it gave before).
  std::string refreshToken;
  std::string scope;
  // Unknown when the provider did not say: good until a server refuses it.
  std::chrono::system_clock::time_point expiresAt{};

  // Expires within `margin` from now; never when unknown.
  bool expiresWithin(std::chrono::seconds margin) const;
};

struct PhOAuth2Result {
  bool ok = false;
  PhOAuth2Token token;
  // Why, for a person: the provider's words or the connection's.
  std::string error;
  // No answer, or a busy provider: worth asking again.
  bool temporary = false;
  // Refused for good -- revoked, expired, a wrong client: asking again
  // does not help until a person signs in again or fixes the client.
  bool refused = false;
};

// A token for the refresh token a person's consent gave.
PH_API PhOAuth2Result phOAuth2Refresh(const PhOAuth2Client &client,
                                      const std::string &refreshToken);
// A token for the client itself (machine to machine, no person).
PH_API PhOAuth2Result phOAuth2ClientCredentials(const PhOAuth2Client &client);
// The tokens for the code a browser came back with.
PH_API PhOAuth2Result phOAuth2ExchangeCode(const PhOAuth2Client &client,
                                           const std::string &code,
                                           const std::string &verifier,
                                           const std::string &redirectUri);

// What SMTP's AUTH XOAUTH2 and IMAP's AUTHENTICATE XOAUTH2 send, in Base64.
PH_API std::string phXOAuth2(const std::string &user,
                             const std::string &accessToken);
// PKCE (RFC 7636): a random verifier, and its S256 challenge.
PH_API std::string phOAuth2Verifier();
PH_API std::string phOAuth2Challenge(const std::string &verifier);

// A person's consent in a browser on this machine (RFC 8252): it listens on
// 127.0.0.1 for the browser to come back with a code, checks the state,
// and exchanges the code (PKCE, so no code is any use to another program).
class PH_API PhOAuth2Consent {
public:
  PhOAuth2Consent();
  ~PhOAuth2Consent();
  PhOAuth2Consent(const PhOAuth2Consent &) = delete;
  PhOAuth2Consent &operator=(const PhOAuth2Consent &) = delete;

  // The URL to open in the browser; empty, with why, when it cannot listen.
  std::string start(const PhOAuth2Client &client, std::string &why);
  // Until the browser comes back and the code is exchanged, `wait` passes or
  // cancel(). Listens no more after.
  PhOAuth2Result wait(std::chrono::milliseconds wait);
  // Any thread: wait() returns.
  void cancel();
  // Where the browser is sent back to, once started.
  std::string redirectUri() const;

private:
  struct Impl;
  std::shared_ptr<Impl> _impl;
};
