#pragma once

#include "core/PhRef.hpp"
#include "network/PhWebhookSignature.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <future>
#include <map>
#include <memory>
#include <string>

class PhOAuth2Resource;

// What a text becomes, for a service that wants its own shape.
enum class PhWebhookFormat {
  // {"text": ...}: n8n, Zapier, anything that reads JSON.
  Json,
  // Slack's incoming webhook: {"text": ...}.
  Slack,
  // Discord's: {"content": ...}.
  Discord,
};

struct PhWebhookOutcome {
  bool ok = false;
  // The last answer's; 0 when none came.
  int status = 0;
  std::string response;
  std::string error;
  int attempts = 0;
};

// Another service's webhook to call -- n8n, Slack, Discord, anything that
// takes an HTTP POST -- as a project asset. What is sent goes out in order on
// the asset's thread, signed as its scheme says; one the other end did not
// take for now (5xx, 429, no answer) is sent again later, holding back those
// after it, and while the other end is away what is sent waits, up to
// queueLimit. The queue is in memory: what waits when the app stops is lost.
//
// No secret is here: `credential` names the one it signs with, and
// `urlSecret` the URL itself when the URL is the secret (Slack's, Discord's).
class PH_API PhWebhookSenderResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhWebhookSenderResource();
  ~PhWebhookSenderResource() override;

  std::string getUrl() const;
  void setUrl(const std::string &url);
  std::string getUrlSecret() const;
  void setUrlSecret(const std::string &name);
  PhWebhookScheme getScheme() const;
  void setScheme(PhWebhookScheme scheme);
  std::string getCredential() const;
  void setCredential(const std::string &credential);
  PhRef<PhOAuth2Resource> getOAuth() const;
  void setOAuth(PhRef<PhOAuth2Resource> oauth);
  std::string getTokenHeader() const;
  void setTokenHeader(const std::string &header);
  std::string getSignatureHeader() const;
  void setSignatureHeader(const std::string &header);
  PhHmacAlgorithm getAlgorithm() const;
  void setAlgorithm(PhHmacAlgorithm algorithm);
  PhDigestEncoding getEncoding() const;
  void setEncoding(PhDigestEncoding encoding);
  std::string getPrefix() const;
  void setPrefix(const std::string &prefix);
  PhWebhookFormat getFormat() const;
  void setFormat(PhWebhookFormat format);
  std::string getContentType() const;
  void setContentType(const std::string &contentType);
  std::map<std::string, std::string> getHeaders() const;
  void setHeaders(const std::map<std::string, std::string> &headers);
  double getTimeout() const;
  void setTimeout(double seconds);
  int getRetries() const;
  void setRetries(int retries);
  double getRetryDelay() const;
  void setRetryDelay(double seconds);
  int getQueueLimit() const;
  void setQueueLimit(int messages);

  // Sends `body` as it is. Any thread. Fails at once when nothing uses the
  // asset: a caller that is not a property holds it enabled.
  std::future<PhWebhookOutcome> submit(std::string body);
  // `text` in the shape `format` says.
  std::string bodyOf(const std::string &text) const;

  // For scripts and the MCP tools: sends and waits for the outcome, holding
  // the asset in use meanwhile; JSON out ({ok, status, response, error}).
  std::string send(const std::string &body);
  std::string sendText(const std::string &text);
  // Sends {"type": "phantom.test"}: the status button.
  std::string test();

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds retryInterval() const override;
  void onEnable() override;
  void onDisable() override;
};
