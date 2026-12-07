#pragma once

#include "core/PhDiagnostic.hpp"
#include "network/PhOAuth2.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>
#include <vector>

// A provider whose URLs and mail scopes are known.
enum class PhOAuth2Provider {
  Custom,
  Google,
  Microsoft,
};

// How it gets its tokens.
enum class PhOAuth2Grant {
  // A person signs in once in a browser (authorize); the refresh token that
  // gives is kept as a secret.
  AuthorizationCode,
  // The client's own id and secret, no person: a service's API.
  ClientCredentials,
};

// An account at an OAuth2 provider, as a project asset: a Mail Sender, a
// Mailbox, a Webhook Sender or an HTTP Request names it in `oauth`, and
// gets its access tokens from here -- kept until they are about to expire,
// asked for one at a time.
//
// No secret is here: `credential` names the one the refresh token is kept
// in (authorize writes it), `clientSecret` the client's.
class PH_API PhOAuth2Resource : public PhResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhOAuth2Resource();
  ~PhOAuth2Resource() override;

  PhOAuth2Provider getProvider() const;
  void setProvider(PhOAuth2Provider provider);
  std::string getTenant() const;
  void setTenant(const std::string &tenant);
  PhOAuth2Grant getGrant() const;
  void setGrant(PhOAuth2Grant grant);
  std::string getAuthorizeUrl() const;
  void setAuthorizeUrl(const std::string &url);
  std::string getTokenUrl() const;
  void setTokenUrl(const std::string &url);
  std::string getClientId() const;
  void setClientId(const std::string &id);
  std::string getClientSecret() const;
  void setClientSecret(const std::string &name);
  std::vector<std::string> getScopes() const;
  void setScopes(const std::vector<std::string> &scopes);
  std::string getUser() const;
  void setUser(const std::string &user);
  std::string getCredential() const;
  void setCredential(const std::string &name);

  PhDiagnostic getStatus() const;

  // A token to use now. Any thread; blocks while it asks the provider. A
  // refusal (revoked, never signed in) is kept, without asking again, until
  // a setting changes or a person signs in.
  PhOAuth2Result accessToken();
  // A server refused `token` (it expired early, or was revoked): the next
  // accessToken() asks for another.
  void invalidate(const std::string &token);

  // Starts a person's sign-in: the browser is asked to open its URL (the
  // editor opens it; headless, it is logged), and when it comes back the
  // refresh token is kept in `credential`. JSON: ok, url, error.
  std::string authorize();
  void cancelAuthorization();
  // Asks for a token now, and says how it went (JSON: ok, error, expiresIn,
  // scope). Tries again what was refused.
  std::string test();

  // The client as the provider and the settings make it, secrets filled in;
  // `why` when it cannot be made yet.
  PhOAuth2Client client(std::string &why) const;

private:
  void settingChanged(std::string_view name);
};
